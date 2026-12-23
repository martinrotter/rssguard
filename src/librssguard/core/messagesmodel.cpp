// For license of this file, see <project-root-folder>/LICENSE.md.

#include "core/messagesmodel.h"

#include "database/databasefactory.h"
#include "database/databasequeries.h"
#include "definitions/definitions.h"
#include "definitions/globals.h"
#include "gui/dialogs/formmain.h"
#include "gui/dialogs/formprogressworker.h"
#include "gui/messagesview.h"
#include "miscellaneous/application.h"
#include "miscellaneous/feedreader.h"
#include "miscellaneous/iconfactory.h"
#include "miscellaneous/localization.h"
#include "miscellaneous/mutex.h"
#include "miscellaneous/settings.h"
#include "miscellaneous/settingskeys.h"
#include "miscellaneous/skinfactory.h"
#include "miscellaneous/textfactory.h"
#include "qtlinq/qtlinq.h"
#include "services/abstract/labelsnode.h"
#include "services/abstract/recyclebin.h"
#include "services/abstract/serviceroot.h"

#include <cmath>

#include <QElapsedTimer>
#include <QFontMetrics>
#include <QPainter>
#include <QPainterPath>
#include <QSqlError>
#include <QSqlField>
#include <QThreadPool>

#define RAD_COLOR 0, 180, 0

MessagesModel::MessagesModel(QObject* parent)
  : QAbstractTableModel(parent), m_canFetchMoreArticles(false), m_view(nullptr),
  m_messageHighlighter(MessageHighlighter::NoHighlighting), m_customDateFormat(QString()),
  m_customTimeFormat(QString()), m_customFormatForDatesOnly(QString()), m_newerArticlesRelativeTime(-1),
  m_selectedItem(nullptr), m_unreadIconType(MessageUnreadIcon::Dot), m_additionalArticleId(0), m_lazyLoading(false),
  m_showFeedIconInFeedColumn(qApp->settings()
                             ->value(GROUP(Messages), SETTING(Messages::ShowFeedIconInFeedColumn))
                             .toBool()) {
  updateFeedIconsDisplay();
  updateDateFormat();
  reloadLazyLoading();
  setupFonts();
  setupIcons();
  setupHeaderData();
  loadMessages(nullptr);
}

MessagesModel::~MessagesModel() {
  qDebugNN << LOGSEC_MESSAGEMODEL << "Destroying MessagesModel instance.";
}

void MessagesModel::setupIcons() {
  m_favoriteIcon = qApp->icons()->fromTheme(QSL("mail-mark-important"));
  m_readIcon = qApp->icons()->fromTheme(QSL("mail-mark-read"));
  m_unreadIcon = m_unreadIconType == MessageUnreadIcon::Dot ? generateUnreadIcon()
                                                            : qApp->icons()->fromTheme(QSL("mail-mark-unread"));
  m_enclosuresIcon = qApp->icons()->fromTheme(QSL("mail-attachment"));

  m_scoreIcons.clear();

  for (int i = int(MSG_SCORE_MIN); i <= int(MSG_SCORE_MAX); i += 10) {
    m_scoreIcons.append(generateIconForScore(double(i)));
  }
}

QIcon MessagesModel::generateIconForScore(double score) {
  QPixmap pix(64, 64);
  QPainter paint(&pix);

  paint.setRenderHint(QPainter::RenderHint::Antialiasing);

  int level = std::min(MSG_SCORE_MAX, std::max(MSG_SCORE_MIN, std::floor(score / 10.0)));
  QPainterPath path;

  path.addRoundedRect(QRectF(2, 2, 60, 60), 5, 5);

  QPen pen(Qt::GlobalColor::black, 2);

  paint.setPen(pen);
  paint.fillPath(path, Qt::GlobalColor::white);
  paint.drawPath(path);

#if QT_VERSION >= 0x050D00 // Qt >= 5.13.0
  path.clear();
#else
  path = QPainterPath();
#endif

  paint.setPen(Qt::GlobalColor::transparent);

  int bar_height = 6 * level;

  path.addRoundedRect(QRectF(2, 64 - bar_height - 2, 60, bar_height), 5, 5);
  paint.fillPath(path, QColor::fromHsv(int(score), 200, 230));

  return pix;
}

QIcon MessagesModel::generateUnreadIcon() {
  QPointF center(64, 64);
  qreal radius = 32;

  QColor custom_clr = qApp->skins()->colorForModel(SkinEnums::PaletteColors::FgInteresting).value<QColor>();

  if (!custom_clr.isValid()) {
    custom_clr = QColor(RAD_COLOR);
  }

  QRadialGradient grad(center, radius);
  grad.setColorAt(0.0, QColor(custom_clr.red(), custom_clr.green(), custom_clr.blue(), 255));
  grad.setColorAt(0.8, QColor(custom_clr.red(), custom_clr.green(), custom_clr.blue(), 0.8 * 255));
  grad.setColorAt(1.0, QColor(custom_clr.red(), custom_clr.green(), custom_clr.blue(), 0.0));

  QPen pen;
  pen.setWidth(96);
  pen.setBrush(grad);

  QPixmap pix(128, 128);
  pix.fill(Qt::GlobalColor::transparent);

  QPainter painter(&pix);
  painter.setRenderHint(QPainter::RenderHint::Antialiasing);
  painter.setPen(pen);
  painter.drawPoint(center);

  return QIcon(pix);
}

int MessagesModel::additionalArticleId() const {
  return m_additionalArticleId;
}

void MessagesModel::setAdditionalArticleId(int additional_article_id) {
  m_additionalArticleId = additional_article_id;

  qDebugNN << LOGSEC_MESSAGEMODEL
           << "Setting additional ID of article to be excluded from filtering or reselected after model reset to"
           << QUOTE_W_SPACE_DOT(additional_article_id);
}

QString MessagesModel::descriptionOfUnreadIcon(MessageUnreadIcon type) {
  switch (type) {
    case MessagesModel::MessageUnreadIcon::Dot:
      return tr("dot");

    case MessagesModel::MessageUnreadIcon::Envelope:
      return tr("envelope");

    case MessagesModel::MessageUnreadIcon::FeedIcon:
      return tr("feed icon");

    default:
      return QString();
  }
}

MessagesView* MessagesModel::view() const {
  return m_view;
}

void MessagesModel::setView(MessagesView* new_view) {
  m_view = new_view;

  connect(m_view, &MessagesView::reachedEndOfList, this, [this]() {
    qDebugNN << LOGSEC_MESSAGEMODEL << "Reached end of article list";

    if (m_canFetchMoreArticles) {
      fetchMoreArticles();
    }
  });
}

void MessagesModel::showQueryError(const QString& error) {
  if (m_selectedItem == nullptr || m_selectedItem->kind() != RootItem::Kind::Probe) {
    return;
  }

  qApp->showGuiMessage(Notification::Event::GeneralEvent,
                       GuiMessage(tr("Error in query"),
                                  tr("There is something wrong with your query: %1").arg(error),
                                  QSystemTrayIcon::MessageIcon::Critical),
                       GuiMessageDestination(true, true),
                       {GuiAction(tr("Edit query…"), m_selectedItem, [query = m_selectedItem]() {
      if (auto* form = qApp->mainForm(); form != nullptr) {
        form->editQuery(query);
      }
    })});
}

void MessagesModel::fetchMoreArticles(int batch_size) {
  qDebugNN << LOGSEC_MESSAGEMODEL << "We need to fetch more articles!";

  try {
    QElapsedTimer tmr;
    tmr.start();

    auto more_messages = fetchMessages(m_hashedLabels, batch_size, m_messages.size(), m_pagedAdditionalArticleId);

    m_canFetchMoreArticles = batch_size > 0 && more_messages.size() >= batch_size;

    // NOTE: Some message data are NOT fetched from database. Fill them directly into the data here.
    for (Message& msg : more_messages) {
      fillComputedMessageData(&msg);
    }

    if (more_messages.isEmpty()) {
      qWarningNN << LOGSEC_MESSAGEMODEL << "There are no more article to fetch, everything is already loaded!";
    }
    else {
      auto sz = m_messages.size();
      auto sz_new = sz + more_messages.size() - 1;

      beginInsertRows(QModelIndex(), sz, sz_new);
      m_messages.reserve(sz_new + 1);
      m_messages.append(more_messages);
      endInsertRows();

      qApp->showGuiMessage(Notification::Event::GeneralEvent,
                           GuiMessage(QString(),
                                      tr("Loaded extra %1 articles in %2 miliseconds")
                                      .arg(QString::number(more_messages.size()), QString::number(tmr.elapsed()))),
                           GuiMessageDestination(false, false, true));
    }
  }
  catch (const ApplicationException& ex) {
    showQueryError(ex.message());

    qCriticalNN << LOGSEC_MESSAGEMODEL << "Error when querying for more articles:" << QUOTE_W_SPACE_DOT(ex.message());
    m_canFetchMoreArticles = false;
  }
}

void MessagesModel::fetchAllArticles() {
  fetchMoreArticles(0);
}

void MessagesModel::sortArticles() {
  if (!reorderLoadedArticles()) {
    fetchInitialArticles();
  }
}

bool MessagesModel::reorderLoadedArticles() {
  if (m_canFetchMoreArticles || m_messages.isEmpty()) {
    // Only part of the articles is loaded, another order needs another part.
    return false;
  }

  const int additional_article_id = m_additionalArticleId;
  QList<int> sorted_ids;

  try {
    // The database still does the sorting, so the order is the very same as with full load,
    // but only IDs of the articles are read, which is much faster than reading them whole.
    sorted_ids = fetchMessageIds(additional_article_id);
  }
  catch (const ApplicationException& ex) {
    qWarningNN << LOGSEC_MESSAGEMODEL
               << "Cannot get order of articles, loading them again:" << QUOTE_W_SPACE_DOT(ex.message());
    return false;
  }

  if (sorted_ids.size() != m_messages.size()) {
    // Loaded articles are not the articles which are in the database now.
    return false;
  }

  QHash<int, int> rows_of_ids;

  rows_of_ids.reserve(m_messages.size());

  for (int row = 0; row < m_messages.size(); row++) {
    rows_of_ids.insert(m_messages.at(row).m_id, row);
  }

  if (rows_of_ids.size() != m_messages.size()) {
    return false;
  }

  QList<int> sorted_rows;

  sorted_rows.reserve(sorted_ids.size());

  for (int id : std::as_const(sorted_ids)) {
    const auto row = rows_of_ids.constFind(id);

    if (row == rows_of_ids.constEnd()) {
      return false;
    }

    sorted_rows.append(row.value());
  }

  QList<Message> sorted_messages;

  sorted_messages.reserve(m_messages.size());

  beginResetModel();

  for (int row : std::as_const(sorted_rows)) {
    sorted_messages.append(m_messages.at(row));

    // Data taken from feeds are refreshed, as they are when articles are loaded again.
    fillComputedMessageData(&sorted_messages.last());
  }

  m_messages.swap(sorted_messages);
  m_pagedAdditionalArticleId = additional_article_id;
  endResetModel();

  return true;
}

namespace {
  // Frees articles which the article list does not show anymore.
  class ArticlesDisposal : public QRunnable {
    public:
      explicit ArticlesDisposal(QList<Message>& articles) {
        m_articles.swap(articles);
      }

      virtual void run() {
        m_articles.clear();
      }

    private:
      QList<Message> m_articles;
  };

  // Empties the list of articles.
  //
  // NOTE: Freeing tens of thousands of articles takes long enough to be felt when another feed gets selected,
  // so a big list is freed out of the GUI thread. The articles of the list were made out of the GUI thread too,
  // by the database worker.
  void disposeArticles(QList<Message>& articles) {
    if (articles.size() < 1000) {
      articles.clear();
    }
    else {
      QThreadPool::globalInstance()->start(new ArticlesDisposal(articles));
    }
  }
} // namespace

void MessagesModel::fetchInitialArticles(int batch_size) {
  qDebugNN << LOGSEC_MESSAGEMODEL << "Repopulate started.";

  qint64 time_clear, time_fetch, time_fill;

  QElapsedTimer tmr;
  tmr.start();

  beginResetModel();
  m_canFetchMoreArticles = false;
  m_pagedAdditionalArticleId = 0;
  disposeArticles(m_messages);
  time_clear = tmr.elapsed();
  tmr.restart();

  try {
    const int additional_article_id = m_additionalArticleId;
    m_messages = fetchMessages(m_hashedLabels, m_lazyLoading ? batch_size : 0, 0, additional_article_id);
    m_canFetchMoreArticles = m_lazyLoading && batch_size > 0 && m_messages.size() >= batch_size;

    time_fetch = tmr.elapsed();
    tmr.restart();

    // NOTE: Some message data are NOT fetched from database. Fill them directly into the data here.
    for (Message& msg : m_messages) {
      fillComputedMessageData(&msg);
    }

    // Later offsets must count the same selected article even if selection changes.
    m_pagedAdditionalArticleId = additional_article_id;
    time_fill = tmr.elapsed();
    tmr.restart();
  }
  catch (const ApplicationException& ex) {
    showQueryError(ex.message());

    qCriticalNN << LOGSEC_MESSAGEMODEL << "Error when setting new msg view query:" << QUOTE_W_SPACE_DOT(ex.message());
    m_canFetchMoreArticles = false;
    m_messages.clear();
  }

  endResetModel();

  if (!m_messages.isEmpty()) {
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         GuiMessage(QString(),
                                    tr("Loaded %1 articles in %2 ms (%3 ms to clear cache, %4 ms for DB data transfer, "
                                       "%5 "
                                       "ms to fill dynamic data)")
                                    .arg(QString::number(m_messages.size()),
                                         QString::number(time_clear + time_fill + time_fetch),
                                         QString::number(time_clear),
                                         QString::number(time_fetch),
                                         QString::number(time_fill))),
                         GuiMessageDestination(false, false, true));
  }

  qDebugNN << LOGSEC_MESSAGEMODEL << "Repopulated model!";
}

int MessagesModel::rowCount(const QModelIndex& parent) const {
  return parent.isValid() ? 0 : m_messages.size();
}

int MessagesModel::columnCount(const QModelIndex& parent) const {
  return parent.isValid() ? 0 : m_headerData.size();
}

bool MessagesModel::setData(const QModelIndex& idx, const QVariant& value, int role) {
  Q_UNUSED(role)

  if (!idx.isValid()) {
    return false;
  }

  auto& msg = messageForRow(idx.row());

  switch (idx.column()) {
    case MSG_MDL_READ_INDEX:
      msg.m_isRead = value.toBool();
      break;

    case MSG_MDL_IMPORTANT_INDEX:
      msg.m_isImportant = value.toBool();
      break;

    case MSG_MDL_DELETED_INDEX:
      msg.m_isDeleted = value.toBool();
      break;

    case MSG_MDL_PDELETED_INDEX:
      msg.m_isPdeleted = value.toBool();
      break;

    case MSG_MDL_LABELS:
      msg.m_assignedLabels = value.value<QList<Label*> >();
      break;

    case MSG_MDL_CONTENTS_KIND:
      return false;

    default:
      throw ApplicationException(tr("cannot set model data for column %1").arg(idx.column()));
      break;
  }

  emit dataChanged(index(idx.row(), 0), index(idx.row(), columnCount() - 1));
  return true;
}

void MessagesModel::setupFonts() {
  QFont fon;
  const bool customize_font = qApp->settings()->value(GROUP(Messages), SETTING(Messages::CustomizeListFont)).toBool();

  if (customize_font) {
    fon.fromString(qApp->settings()
                   ->value(GROUP(Messages), Messages::ListFont, Application::font("MessagesView").toString())
                   .toString());
  }
  else {
    fon = QApplication::font("MessagesView");
  }

  m_normalFont = fon;
  m_unreadFont = m_normalFont;
  m_unreadFont.setBold(true);

  const QString unread_font_description = qApp->settings()->value(GROUP(Messages), Messages::ListFontUnread).toString();
  QFont unread_font;

  if (customize_font && !unread_font_description.isEmpty() && unread_font.fromString(unread_font_description)) {
    m_unreadFont = unread_font;
  }

  m_normalStrikedFont = m_normalFont;
  m_unreadStrikedFont = m_unreadFont;
  m_normalStrikedFont.setStrikeOut(true);
  m_unreadStrikedFont.setStrikeOut(true);
}

bool MessagesModel::hasUniformFontHeights() const {
  return QFontMetrics(m_normalFont).height() == QFontMetrics(m_unreadFont).height();
}

void MessagesModel::loadMessages(RootItem* item, bool keep_additional_article_id) {
  m_selectedItem = item;

  if (!keep_additional_article_id) {
    m_additionalArticleId = 0;
  }

  if (item != nullptr) {
    auto* acc = item->account();
    m_hashedFeeds = acc->getPrimaryIdHashedSubTreeFeeds();
    m_hashedLabels = acc->labelsNode()->getHashedLabels();
  }
  else {
    m_hashedFeeds.clear();
    m_hashedLabels.clear();
  }

  if (item == nullptr) {
    setFilter(QSL(DEFAULT_SQL_MESSAGES_FILTER));
  }
  else {
    if (!item->account()->loadMessagesForItem(item, this)) {
      setFilter(QSL(DEFAULT_SQL_MESSAGES_FILTER));
      qCriticalNN << LOGSEC_MESSAGEMODEL << "Loading of messages from item '" << item->title() << "' failed.";
      qApp->showGuiMessage(Notification::Event::GeneralEvent,
                           {tr("Loading of articles from item '%1' failed").arg(item->title()),
                            tr("Loading of articles failed, maybe articles could not be downloaded."),
                            QSystemTrayIcon::MessageIcon::Critical});
    }
  }

  fetchInitialArticles();
}

bool MessagesModel::setMessageImportantById(int article_id, RootItem::Importance important) {
  auto row = rowForMessage(article_id);

  if (row < 0) {
    return false;
  }

  return setData(index(row, MSG_MDL_IMPORTANT_INDEX), int(important));
}

void MessagesModel::highlightMessages(MessagesModel::MessageHighlighter highlighter) {
  m_messageHighlighter = highlighter;

  reloadWholeLayout();
}

int MessagesModel::messageId(int row_index) const {
  return data(row_index, MSG_MDL_ID_INDEX).toInt();
}

RootItem::Importance MessagesModel::messageImportance(int row_index) const {
  return RootItem::Importance(data(row_index, MSG_MDL_IMPORTANT_INDEX).toInt());
}

RootItem* MessagesModel::loadedItem() const {
  return m_selectedItem;
}

Feed* MessagesModel::feedById(int id) const {
  return m_hashedFeeds.value(id);
}

void MessagesModel::editFeedOfMessage(const Message& msg) {
  auto* fd = m_hashedFeeds.value(msg.m_feedId);

  if (fd == nullptr) {
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         GuiMessage(tr("Feed not found"),
                                    tr("Feed cannot be edited because it was not found, this is weird."),
                                    QSystemTrayIcon::MessageIcon::Critical));
  }
  else if (!fd->canBeEdited()) {
    qApp
    ->showGuiMessage(Notification::Event::GeneralEvent,
                     {tr("Cannot edit feed"),
                      tr("The feed cannot be edited because this particular feed (or account) does not support it."),
                      QSystemTrayIcon::MessageIcon::Warning});
  }
  else if (!qApp->feedUpdateLock()->tryLock()) {
    // Lock was not obtained because
    // it is used probably by feed updater or application
    // is quitting.
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         {tr("Cannot edit feed"),
                          tr("The feed cannot be edited because another critical operation is ongoing."),
                          QSystemTrayIcon::MessageIcon::Warning});
  }
  else {
    fd->account()->editItems({fd});
    qApp->feedUpdateLock()->unlock();

    // NOTE: Feed title or other data could be changed.
    for (Message& msg : m_messages) {
      fillComputedMessageData(&msg);
    }

    if (!m_messages.isEmpty()) {
      emit dataChanged(index(0, MSG_MDL_FEED_TITLE_INDEX), index(rowCount() - 1, MSG_MDL_FEED_TITLE_INDEX));
    }
  }
}

void MessagesModel::updateDateFormat() {
  if (qApp->settings()->value(GROUP(Messages), SETTING(Messages::UseCustomDate)).toBool()) {
    m_customDateFormat = qApp->settings()->value(GROUP(Messages), SETTING(Messages::CustomDateFormat)).toString();
  }
  else {
    m_customDateFormat = QString();
  }

  if (qApp->settings()->value(GROUP(Messages), SETTING(Messages::UseCustomTime)).toBool()) {
    m_customTimeFormat = qApp->settings()->value(GROUP(Messages), SETTING(Messages::CustomTimeFormat)).toString();
  }
  else {
    m_customTimeFormat = QString();
  }

  if (qApp->settings()->value(GROUP(Messages), SETTING(Messages::UseCustomFormatForDatesOnly)).toBool()) {
    m_customFormatForDatesOnly =
      qApp->settings()->value(GROUP(Messages), SETTING(Messages::CustomFormatForDatesOnly)).toString();
  }
  else {
    m_customFormatForDatesOnly = QString();
  }

  m_newerArticlesRelativeTime =
    qApp->settings()->value(GROUP(Messages), SETTING(Messages::RelativeTimeForNewerArticles)).toInt();
}

void MessagesModel::updateFeedIconsDisplay() {
  m_unreadIconType =
    MessageUnreadIcon(qApp->settings()->value(GROUP(Messages), SETTING(Messages::UnreadIconType)).toInt());
}

void MessagesModel::reloadLazyLoading() {
  m_lazyLoading = qApp->settings()->value(GROUP(Messages), SETTING(Messages::ArticleListLazyLoading)).toBool();
}

void MessagesModel::reloadWholeLayout() {
  emit layoutAboutToBeChanged();
  emit layoutChanged();
}

void MessagesModel::reloadChangedLayout(const QModelIndexList& indices, bool reload_full_row) {
  if (indices.isEmpty()) {
    return;
  }

  // Group indices by row.
  QMap<int, QPair<int, int> > row_ranges; // row -> (minCol, maxCol)

  for (const QModelIndex& idx : indices) {
    int row = idx.row();
    int col = idx.column();

    if (!row_ranges.contains(row)) {
      row_ranges[row] = {col, col};
    }
    else {
      row_ranges[row].first = qMin(row_ranges[row].first, col);
      row_ranges[row].second = qMax(row_ranges[row].second, col);
    }
  }

  QList<int> rows = row_ranges.keys();
  int col_count = columnCount();

  std::sort(rows.begin(), rows.end());

  for (int i = 1, block_start = 0; i <= rows.size(); i++) {
    // Check if we reached end or found a gap.
    if (i == rows.size() || rows[i] != rows[i - 1] + 1) {
      int start_row = rows[block_start];
      int end_row = rows[i - 1];

      // Find min/max columns across the block.
      int min_col;
      int max_col;

      if (reload_full_row) {
        min_col = 0;
        max_col = col_count - 1;
      }
      else {
        min_col = row_ranges[start_row].first;
        max_col = row_ranges[start_row].second;

        for (int j = block_start + 1; j < i; ++j) {
          min_col = qMin(min_col, row_ranges[rows[j]].first);
          max_col = qMax(max_col, row_ranges[rows[j]].second);
        }
      }

      qDebugNN << LOGSEC_MESSAGEMODEL << "Continuous block of changed indexes in article model:";
      qDebugNN << LOGSEC_MESSAGEMODEL << "  rows:" << start_row << ":" << end_row;
      qDebugNN << LOGSEC_MESSAGEMODEL << "  cols:" << min_col << ":" << max_col;

      emit dataChanged(index(start_row, min_col), index(end_row, max_col));

      block_start = i;
    }
  }
}

Message& MessagesModel::messageForRow(int row) {
  if (row >= 0 && row < m_messages.size()) {
    return m_messages[row];
  }
  else {
    throw ApplicationException(tr("article with row %1 not found").arg(row));
  }
}

int MessagesModel::rowForMessage(int message_id) const {
  int i = 0;

  for (const auto& msg : m_messages) {
    if (msg.m_id == message_id) {
      return i;
    }

    i++;
  }

  return -1;
}

QModelIndex MessagesModel::indexForMessage(int message_id) const {
  auto rw = rowForMessage(message_id);

  if (rw < 0) {
    return QModelIndex();
  }
  else {
    return index(rw, MSG_MDL_TITLE_INDEX);
  }
}

const Message& MessagesModel::messageForRow(int row) const {
  if (row >= 0 && row < m_messages.size()) {
    return m_messages[row];
  }
  else {
    throw ApplicationException(tr("article with row %1 not found").arg(row));
  }
}

void MessagesModel::setupHeaderData() {
  m_headerData << tr("Id") << tr("Read") << tr("Important") << tr("Deleted") << tr("Permanently deleted")
               << tr("Feed ID") << tr("Title") << tr("URL") << tr("Author") << tr("Published") << tr("Received")
               << tr("Contents") << tr("Score") << tr("Account ID") << tr("Custom ID") << tr("Custom data")
               << tr("Feed") << tr("Has attachments") << tr("Assigned labels") << tr("Content kind");

  m_tooltipData << tr("ID of the article.") << tr("Is article read?") << tr("Is article important?")
                << tr("Is article deleted?") << tr("Is article permanently deleted from recycle bin?")
                << tr("ID of feed which this article belongs to.") << tr("Title of the article.")
                << tr("Url of the article.") << tr("Author of the article.") << tr("Creation date of the article.")
                << tr("Date and time when the article was received.") << tr("Contents of the article.")
                << tr("Score of the article.") << tr("Account ID of the article.") << tr("Custom ID of the article.")
                << tr("Custom account-specific data of the article.") << tr("Name of feed of the article.")
                << tr("Indication of attachments presence within the article.")
                << tr("Labels assigned to the article.") << tr("Kind of content saved for the article.");
}

QString MessagesModel::contentsKindLabel(Message::ContentsKind kind) {
  switch (kind) {
    case Message::ContentsKind::Adjusted:
      return tr("Adjusted");

    case Message::ContentsKind::FetchedHtml:
      return tr("Readable HTML");

    case Message::ContentsKind::FetchedText:
      return tr("Plain text");

    case Message::ContentsKind::FetchedRaw:
      return tr("Full page HTML");

    case Message::ContentsKind::Original:
    default:
      return tr("Original");
  }
}

QList<Message>& MessagesModel::messages() {
  return m_messages;
}

bool MessagesModel::lazyLoading() const {
  return m_lazyLoading;
}

Qt::ItemFlags MessagesModel::flags(const QModelIndex& index) const {
  if (index.isValid()) {
    const auto flags = Qt::ItemFlag::ItemIsSelectable | Qt::ItemFlag::ItemIsEnabled |
      Qt::ItemFlag::ItemNeverHasChildren;
    return index.column() == MSG_MDL_CONTENTS_KIND ? flags : flags | Qt::ItemFlag::ItemIsEditable;
  }
  else {
    return Qt::ItemFlag::NoItemFlags;
  }
}

QList<Message> MessagesModel::messagesAt(const QList<int>& row_indices) const {
  QList<Message> msgs;
  msgs.reserve(row_indices.size());

  for (int idx : row_indices) {
    msgs << messageForRow(idx);
  }

  return msgs;
}

QString escapeCsv(const QString& value) {
  bool needs_quoting = value.contains(QL1C(',')) || value.contains(QL1C(';')) || value.contains(QL1C('"')) ||
    value.contains(QL1C('\n')) || value.contains(QL1C('\r'));

  if (!needs_quoting) {
    return value;
  }

  QString escaped = value;

  escaped.replace(QSL("\""), QSL("\"\""));
  escaped.replace(QSL("\r\n"), QSL("\n")).replace(QSL("\r"), QSL("\n")).replace(QSL("\n"), QSL("\r\n"));

  return QSL("\"%1\"").arg(escaped);
}

QString MessagesModel::formattedDataOfArticles(const QString& line_pattern,
                                               bool escape_csv,
                                               const QModelIndexList& selection) const {
  QString csv;
  int column_count = columnCount();

  for (const QModelIndex& article_idx : selection) {
    auto article_pattern = line_pattern;

    for (int clmn = 0; clmn < column_count; clmn++) {
      auto placeholder = QSL("%%1%").arg(clmn);

      if (!line_pattern.contains(placeholder)) {
        continue;
      }

      auto real_value = data(index(article_idx.row(), clmn), Qt::ItemDataRole::EditRole).toString();

      article_pattern.replace(placeholder, escape_csv ? escapeCsv(real_value) : real_value);
    }

    csv.append(article_pattern);
    csv.append(TextFactory::newline());
  }

  return csv;
}

QVariant MessagesModel::data(int row, int column, int role) const {
  return data(index(row, column), role);
}

QVariant MessagesModel::data(const QModelIndex& idx, int role) const {
  if (!idx.isValid()) {
    return QVariant();
  }

  switch (role) {
    case Qt::ItemDataRole::EditRole: {
      const Message& msg = messageForRow(idx.row());

      switch (idx.column()) {
        case MSG_MDL_ID_INDEX:
          return msg.m_id;

        case MSG_MDL_READ_INDEX:
          return msg.m_isRead;

        case MSG_MDL_IMPORTANT_INDEX:
          return msg.m_isImportant;

        case MSG_MDL_DELETED_INDEX:
          return msg.m_isDeleted;

        case MSG_MDL_PDELETED_INDEX:
          return msg.m_isPdeleted;

        case MSG_MDL_FEED_ID_INDEX:
          return msg.m_feedId;

        case MSG_MDL_TITLE_INDEX:
          return msg.m_title;

        case MSG_MDL_URL_INDEX:
          return msg.m_url;

        case MSG_MDL_AUTHOR_INDEX:
          return msg.m_author;

        case MSG_MDL_DCREATED_INDEX:
          return msg.m_created;

        case MSG_MDL_DRETRIEVED_INDEX:
          return msg.m_retrieved;

        case MSG_MDL_CONTENTS_INDEX:
          return msg.m_contents;

        case MSG_MDL_SCORE_INDEX:
          return msg.m_score;

        case MSG_MDL_ACCOUNT_ID_INDEX:
          return msg.m_accountId;

        case MSG_MDL_CUSTOM_ID_INDEX:
          return msg.m_customId;

        case MSG_MDL_CUSTOM_DATA_INDEX:
          return msg.m_customData;

        case MSG_MDL_FEED_TITLE_INDEX:
          return msg.m_feedTitle;

        case MSG_MDL_HAS_ENCLOSURES:
          return !msg.m_enclosures.isEmpty();

        case MSG_MDL_LABELS:
          return QVariant::fromValue(msg.m_assignedLabels);

        case MSG_MDL_CONTENTS_KIND:
          return int(msg.m_contentsKind);

        default:
          throw ApplicationException(tr("article model column %1 is out of range").arg(idx.column()));
      }
    }

    case Qt::ItemDataRole::DisplayRole: {
      int index_column = idx.column();

      if (index_column == MSG_MDL_DCREATED_INDEX || index_column == MSG_MDL_DRETRIEVED_INDEX) {
        QDateTime utc_dt = data(idx, Qt::ItemDataRole::EditRole).toDateTime();
        QDateTime dt = utc_dt.toLocalTime();

        if (dt.date() == QDate::currentDate() && !m_customTimeFormat.isEmpty()) {
          return dt.toString(m_customTimeFormat);
        }
        else if (!m_customFormatForDatesOnly.isEmpty() && utc_dt.time().hour() == 0 && utc_dt.time().minute() == 0 &&
                 utc_dt.time().second() == 0) {
          return dt.toString(m_customFormatForDatesOnly);
        }
        else if (m_newerArticlesRelativeTime > 0 &&
                 dt.daysTo(QDateTime::currentDateTime()) <= m_newerArticlesRelativeTime) {
          auto secs_difference = dt.secsTo(QDateTime::currentDateTime());

          if (secs_difference >= 2419200) {
            // More than 1 week.
            return tr("%n months ago", nullptr, secs_difference / 2419200);
          }
          else if (secs_difference >= 604800) {
            // More than 1 week.
            return tr("%n weeks ago", nullptr, secs_difference / 604800);
          }
          else if (secs_difference >= 172800) {
            // At least 2 days.
            return tr("%n days ago", nullptr, secs_difference / 86400);
          }
          else if (secs_difference >= 86400) {
            // 1 day.
            return tr("yesterday");
          }
          else if (secs_difference >= 3600) {
            // Less than a day.
            return tr("%n hours ago", nullptr, secs_difference / 3600);
          }
          else if (secs_difference >= 120) {
            // Less then 1 hour ago.
            return tr("%n minutes ago", nullptr, secs_difference / 60);
          }
          else {
            return tr("just now");
          }
        }
        else if (m_customDateFormat.isEmpty()) {
          return QLocale().toString(dt, QLocale::FormatType::ShortFormat);
        }
        else {
          return dt.toString(m_customDateFormat);
        }
      }
      else if (index_column == MSG_MDL_CONTENTS_INDEX) {
        // Do not display full contents here.
        QString contents = data(idx, Qt::ItemDataRole::EditRole).toString().mid(0, 64).simplified() + QL1S("...");
        return contents;
      }
      else if (index_column == MSG_MDL_LABELS) {
        const Message& msg = messageForRow(idx.row());

        return formatLabels(msg.m_assignedLabels);
      }
      else if (index_column == MSG_MDL_CONTENTS_KIND) {
        return contentsKindLabel(messageForRow(idx.row()).m_contentsKind);
      }
      else if (index_column == MSG_MDL_AUTHOR_INDEX) {
        const QString author_name = data(idx, Qt::ItemDataRole::EditRole).toString();
        return author_name.isEmpty() ? QSL("-") : author_name;
      }
      else if (index_column != MSG_MDL_IMPORTANT_INDEX && index_column != MSG_MDL_READ_INDEX &&
               index_column != MSG_MDL_HAS_ENCLOSURES && index_column != MSG_MDL_SCORE_INDEX) {
        return data(idx, Qt::ItemDataRole::EditRole);
      }
      else {
        return QVariant();
      }
    }

    case TEXT_DIRECTION_ROLE: {
      int index_column = idx.column();

      if (index_column != MSG_MDL_TITLE_INDEX && index_column != MSG_MDL_FEED_TITLE_INDEX &&
          index_column != MSG_MDL_AUTHOR_INDEX) {
        return Qt::LayoutDirection::LayoutDirectionAuto;
      }
      else {
        const Message& msg = messageForRow(idx.row());
        RtlBehavior rtl_mode = msg.m_rtlBehavior;

        return (rtl_mode == RtlBehavior::Everywhere || rtl_mode == RtlBehavior::EverywhereExceptFeedList)
                 ? Qt::LayoutDirection::RightToLeft
                 : Qt::LayoutDirection::LayoutDirectionAuto;
      }
    }

    case Qt::ItemDataRole::ToolTipRole: {
      if (!qApp->settings()->value(GROUP(Feeds), SETTING(Feeds::EnableTooltipsFeedsMessages)).toBool()) {
        return QVariant();
      }
      else {
        if (idx.column() == MSG_MDL_SCORE_INDEX) {
          return data(idx, Qt::ItemDataRole::EditRole);
        }
        else if (idx.column() == MSG_MDL_URL_INDEX) {
          return TextFactory::shorten(data(idx, Qt::ItemDataRole::EditRole).toString(), TEXT_TOOLTIP_LIMIT);
        }
        else if (idx.column() == MSG_MDL_DCREATED_INDEX || idx.column() == MSG_MDL_DRETRIEVED_INDEX) {
          return qApp->localization()
                 ->loadedLocale()
                 .toString(data(idx, Qt::ItemDataRole::EditRole).toDateTime().toLocalTime(),
                           QLocale::FormatType::LongFormat);
        }
        else if (idx.column() == MSG_MDL_READ_INDEX && m_unreadIconType == MessageUnreadIcon::FeedIcon) {
          return data(idx.row(), MSG_MDL_FEED_TITLE_INDEX, Qt::ItemDataRole::EditRole);
        }
        else {
          return data(idx, Qt::ItemDataRole::DisplayRole);
        }
      }
    }

    case Qt::ItemDataRole::FontRole: {
      QModelIndex idx_read = index(idx.row(), MSG_MDL_READ_INDEX);
      QVariant data_read = data(idx_read, Qt::ItemDataRole::EditRole);
      const bool is_bin = qobject_cast<RecycleBin*>(loadedItem()) != nullptr;
      bool striked;

      if (is_bin) {
        QModelIndex idx_del = index(idx.row(), MSG_MDL_DELETED_INDEX);
        QModelIndex idx_pdel = index(idx.row(), MSG_MDL_PDELETED_INDEX);

        // NOTE: If we are in the bin and the article is permanently deleted (deleted from recycle bin)
        // or it is NOT deleted (it was restored from bin), then draw as striked.
        striked =
          data(idx_pdel, Qt::ItemDataRole::EditRole).toBool() || !data(idx_del, Qt::ItemDataRole::EditRole).toBool();
      }
      else {
        QModelIndex idx_del = index(idx.row(), MSG_MDL_DELETED_INDEX);

        striked = data(idx_del, Qt::ItemDataRole::EditRole).toBool();
      }

      if (data_read.toBool()) {
        return striked ? m_normalStrikedFont : m_normalFont;
      }
      else {
        return striked ? m_unreadStrikedFont : m_unreadFont;
      }
    }

    case Qt::ItemDataRole::ForegroundRole:
    case HIGHLIGHTED_FOREGROUND_ROLE: {
      if (Globals::hasFlag(m_messageHighlighter, MessageHighlighter::HighlightImportant)) {
        QModelIndex idx_important = index(idx.row(), MSG_MDL_IMPORTANT_INDEX);
        bool is_important = data(idx_important, Qt::ItemDataRole::EditRole).toBool();

        if (is_important) {
          return qApp->skins()->colorForModel(role == Qt::ItemDataRole::ForegroundRole
                                                ? SkinEnums::PaletteColors::FgInteresting
                                                : SkinEnums::PaletteColors::FgSelectedInteresting);
        }
      }

      if (Globals::hasFlag(m_messageHighlighter, MessageHighlighter::HighlightUnread)) {
        QModelIndex idx_read = index(idx.row(), MSG_MDL_READ_INDEX);
        bool is_read = data(idx_read, Qt::ItemDataRole::EditRole).toBool();

        if (!is_read) {
          return qApp->skins()->colorForModel(role == Qt::ItemDataRole::ForegroundRole
                                                ? SkinEnums::PaletteColors::FgInteresting
                                                : SkinEnums::PaletteColors::FgSelectedInteresting);
        }
      }

      return QVariant();
    }

    case Qt::ItemDataRole::DecorationRole: {
      const int index_column = idx.column();

      if (index_column == MSG_MDL_READ_INDEX) {
        if (m_unreadIconType == MessageUnreadIcon::FeedIcon && m_selectedItem != nullptr) {
          QModelIndex idx_feedid = index(idx.row(), MSG_MDL_FEED_ID_INDEX);
          QVariant dta = data(idx_feedid, Qt::ItemDataRole::EditRole);
          int feed_id = dta.toInt();

          auto* fd = feedById(feed_id);

          if (fd == nullptr) {
            return qApp->icons()->fromTheme(QSL("application-rss+xml"));
          }
          else {
            return fd->icon();
          }
        }
        else {
          QModelIndex idx_read = index(idx.row(), MSG_MDL_READ_INDEX);
          QVariant dta = data(idx_read, Qt::ItemDataRole::EditRole);

          if (m_unreadIconType == MessageUnreadIcon::Dot) {
            return dta.toBool() ? QVariant() : m_unreadIcon;
          }
          else {
            return dta.toBool() ? m_readIcon : m_unreadIcon;
          }
        }
      }
      else if (index_column == MSG_MDL_IMPORTANT_INDEX) {
        QModelIndex idx_important = index(idx.row(), MSG_MDL_IMPORTANT_INDEX);
        QVariant dta = data(idx_important, Qt::ItemDataRole::EditRole);

        return dta.toBool() ? m_favoriteIcon : QVariant();
      }
      else if (index_column == MSG_MDL_FEED_TITLE_INDEX) {
        if (m_selectedItem != nullptr && m_showFeedIconInFeedColumn) {
          QModelIndex idx_feedid = index(idx.row(), MSG_MDL_FEED_ID_INDEX);
          int feed_id = data(idx_feedid, Qt::ItemDataRole::EditRole).toInt();
          auto* fd = feedById(feed_id);

          if (fd != nullptr) {
            auto fd_icon = fd->icon();

            if (!fd_icon.isNull()) {
              return fd_icon;
            }
          }
        }
      }
      else if (index_column == MSG_MDL_HAS_ENCLOSURES) {
        QModelIndex idx_enc = index(idx.row(), MSG_MDL_HAS_ENCLOSURES);
        QVariant dta = data(idx_enc, Qt::ItemDataRole::EditRole);

        return dta.toBool() ? m_enclosuresIcon : QVariant();
      }
      else if (index_column == MSG_MDL_SCORE_INDEX) {
        QVariant dta = data(idx, Qt::ItemDataRole::EditRole);
        int level = std::min(MSG_SCORE_MAX, std::max(MSG_SCORE_MIN, std::floor(dta.toDouble() / 10.0)));

        if (level < 0 || level >= m_scoreIcons.size()) {
          return QVariant();
        }
        else {
          return m_scoreIcons.at(level);
        }
      }
      else {
        return QVariant();
      }
    }

    default:
      return QVariant();
  }
}

void MessagesModel::switchMessageReadUnread(int row_index) {
  RootItem::ReadStatus current_read = RootItem::ReadStatus(data(row_index, MSG_MDL_READ_INDEX).toInt());

  setMessageRead(row_index,
                 current_read == RootItem::ReadStatus::Read ? RootItem::ReadStatus::Unread
                                                            : RootItem::ReadStatus::Read);
}

void MessagesModel::setMessageRead(int row_index, RootItem::ReadStatus read) {
  if (data(row_index, MSG_MDL_READ_INDEX).toInt() == int(read)) {
    // Read status is the same is the one currently set.
    // In that case, no extra work is needed.
    return;
  }

  const Message& message = messageForRow(row_index);

  m_selectedItem->account()->onBeforeSetMessagesRead(m_selectedItem, {message.m_customId}, read);

  // Rewrite "visible" data in the model.
  bool working_change = setData(index(row_index, MSG_MDL_READ_INDEX), int(read));

  if (!working_change) {
    // If rewriting in the model failed, then cancel all actions.
    qDebugNN << "Setting of new data to the model failed for message read change.";
    return;
  }

  qApp->database()->worker()->write([&message, &read](const QSqlDatabase& db) {
    DatabaseQueries::markMessagesReadUnread(db, {QString::number(message.m_id)}, read);
  });

  m_selectedItem->account()->onAfterSetMessagesRead(m_selectedItem, {message}, read);
}

bool MessagesModel::setMessageReadById(int article_id, RootItem::ReadStatus read) {
  auto row = rowForMessage(article_id);

  if (row < 0) {
    return false;
  }

  return setData(index(row, MSG_MDL_READ_INDEX), int(read));
}

bool MessagesModel::setMessageLabelsById(const QList<Message>& msgs) {
  QHash<int, const Message*> messages_by_id;
  messages_by_id.reserve(msgs.size());

  for (const Message& msg : msgs) {
    messages_by_id.insert(msg.m_id, &msg);
  }

  QModelIndexList changed_indices;
  changed_indices.reserve(msgs.size());

  blockSignals(true);

  for (int row = 0; row < m_messages.size(); ++row) {
    const auto found = messages_by_id.constFind(m_messages.at(row).m_id);

    if (found != messages_by_id.cend()) {
      m_messages[row].m_assignedLabels = found.value()->m_assignedLabels;
      changed_indices.append(index(row, MSG_MDL_LABELS));
    }
  }

  blockSignals(false);

  if (!changed_indices.isEmpty()) {
    reloadChangedLayout(changed_indices);
  }

  return true;
}

void MessagesModel::updateSourceArticle(const Message& msg) {
  auto* feed = feedById(msg.m_feedId);

  if (feed == nullptr) {
    return;
  }

  Message saved;
  try {
    QList<Message> msgs{msg};
    const auto report = DatabaseQueries::updateMessages(qApp->database(), qApp->settings(), msgs, feed, true, false);
    report.throwIfFailed();

    if (report.m_all.isEmpty()) {
      return;
    }

    saved = report.m_all.constFirst();
  }
  catch (const ApplicationException& ex) {
    qCriticalNN << LOGSEC_MESSAGEMODEL << "Failed to update source article:" << QUOTE_W_SPACE_DOT(ex.message());
    return;
  }

  const int row = rowForMessage(saved.m_id);

  if (row < 0 || row >= m_messages.size()) {
    return;
  }

  const auto& previous = messageForRow(row);
  const bool deletion_state_changed =
    previous.m_isDeleted != saved.m_isDeleted || previous.m_isPdeleted != saved.m_isPdeleted;
  m_messages[row] = saved;
  reloadChangedLayout({indexForMessage(saved.m_id)}, true);

  if (deletion_state_changed) {
    emit messageDeletionStateChanged();
  }
}

QString MessagesModel::formatLabels(const QList<Label*>& labels) const {
  auto label_titles = qlinq::from(labels)
    .select([](const Label* label) {
    return label != nullptr ? label->title() : QString();
  })
    .where([](const QString& title) {
    return !title.isEmpty();
  })
    .toList();

  return label_titles.join(QL1C(','));
}

void MessagesModel::fillComputedMessageData(Message* msg) {
  auto* fd = feedById(msg->m_feedId);

  msg->m_rtlBehavior = fd != nullptr ? fd->rtlBehavior() : msg->m_rtlBehavior;
  msg->m_feedTitle = fd != nullptr ? fd->title() : msg->m_feedTitle;
  msg->m_feedCustomId = fd != nullptr ? fd->customId() : QString();
}

void MessagesModel::switchMessageImportance(int row_index) {
  const QModelIndex target_index = index(row_index, MSG_MDL_IMPORTANT_INDEX);
  const RootItem::Importance current_importance = (RootItem::Importance)data(target_index).toInt();
  const RootItem::Importance next_importance = current_importance == RootItem::Importance::Important
                                                 ? RootItem::Importance::NotImportant
                                                 : RootItem::Importance::Important;
  const Message& message = messageForRow(row_index);
  const QPair<Message, RootItem::Importance> pair(message, next_importance);

  m_selectedItem->account()->onBeforeSwitchMessageImportance(m_selectedItem, {pair});

  // Rewrite "visible" data in the model.
  const bool working_change = setData(target_index, int(next_importance));

  if (!working_change) {
    // If rewriting in the model failed, then cancel all actions.
    qDebugNN << LOGSEC_MESSAGEMODEL << "Setting of new data to the model failed for message importance change.";
    return;
  }

  // Commit changes.
  qApp->database()->worker()->write([&](const QSqlDatabase& db) {
    DatabaseQueries::markMessageImportant(db, message.m_id, next_importance);
  });

  m_selectedItem->account()->onAfterSwitchMessageImportance(m_selectedItem,
                                                            QList<QPair<Message, RootItem::Importance> >() << pair);
}

void MessagesModel::switchBatchMessageImportance(const QModelIndexList& messages) {
  QStringList message_ids;
  message_ids.reserve(messages.size());

  QList<QPair<Message, RootItem::Importance> > message_states;
  message_states.reserve(messages.size());

  QModelIndexList changed_indices;
  changed_indices.reserve(messages.size());

  // Obtain IDs of all desired messages.
  blockSignals(true);

  for (const QModelIndex& message : messages) {
    const Message& msg = messageForRow(message.row());
    const RootItem::Importance message_importance = RootItem::Importance(msg.m_isImportant);

    message_states.append(QPair<Message, RootItem::Importance>(msg,
                                                               message_importance == RootItem::Importance::Important
                                                                 ? RootItem::Importance::NotImportant
                                                                 : RootItem::Importance::Important));
    message_ids.append(QString::number(msg.m_id));
    QModelIndex idx_msg_imp = index(message.row(), MSG_MDL_IMPORTANT_INDEX);

    setData(idx_msg_imp,
            message_importance == RootItem::Importance::Important ? int(RootItem::Importance::NotImportant)
                                                                  : int(RootItem::Importance::Important));

    changed_indices.append(idx_msg_imp);
  }

  blockSignals(false);
  reloadChangedLayout(changed_indices, true);

  m_selectedItem->account()->onBeforeSwitchMessageImportance(m_selectedItem, message_states);

  qApp->database()->worker()->write([&](const QSqlDatabase& db) {
    DatabaseQueries::switchMessagesImportance(db, message_ids);
  });

  m_selectedItem->account()->onAfterSwitchMessageImportance(m_selectedItem, message_states);
}

bool MessagesModel::canDeleteMessage(const QModelIndex& message) const {
  if (!message.isValid() || m_selectedItem == nullptr) {
    return false;
  }

  const auto& article = messageForRow(message.row());
  const bool in_recycle_bin = m_selectedItem->kind() == RootItem::Kind::Bin;
  return !article.m_isPdeleted && (article.m_isDeleted == in_recycle_bin);
}

bool MessagesModel::canRestoreMessage(const QModelIndex& message) const {
  if (!message.isValid() || m_selectedItem == nullptr) {
    return false;
  }

  const auto& article = messageForRow(message.row());
  // A row just deleted from the recycle bin can still be restored while it is visible.
  return article.m_isDeleted || article.m_isPdeleted;
}

bool MessagesModel::setBatchMessagesDeleted(const QModelIndexList& messages) {
  QStringList message_ids;
  message_ids.reserve(messages.size());

  QList<Message> msgs;
  msgs.reserve(messages.size());

  QModelIndexList changed_indices;
  changed_indices.reserve(messages.size());

  blockSignals(true);

  // Obtain IDs of all desired messages.
  for (const QModelIndex& message : messages) {
    if (!canDeleteMessage(message)) {
      continue;
    }

    const Message& msg = messageForRow(message.row());

    msgs.append(msg);
    message_ids.append(QString::number(msg.m_id));

    QModelIndex idx_del;

    if (m_selectedItem->kind() == RootItem::Kind::Bin) {
      idx_del = index(message.row(), MSG_MDL_PDELETED_INDEX);
    }
    else {
      idx_del = index(message.row(), MSG_MDL_DELETED_INDEX);
    }

    setData(idx_del, 1);
    changed_indices.append(idx_del);
  }

  blockSignals(false);

  if (message_ids.isEmpty()) {
    return false;
  }

  reloadChangedLayout(changed_indices, true);

  m_selectedItem->account()->onBeforeMessagesDelete(m_selectedItem, msgs);

  if (m_selectedItem->kind() != RootItem::Kind::Bin) {
    qApp->database()->worker()->write([&](const QSqlDatabase& db) {
      DatabaseQueries::deleteOrRestoreMessagesToFromBin(db, message_ids, true);
    });
  }
  else {
    qApp->database()->worker()->write([&](const QSqlDatabase& db) {
      DatabaseQueries::permanentlyDeleteMessages(db, message_ids);
    });
  }

  m_selectedItem->account()->onAfterMessagesDelete(m_selectedItem, msgs);
  emit messageDeletionStateChanged();
  return true;
}

void MessagesModel::fetchFullArticleContents(const QModelIndexList& articles) {
  if (const auto reason = FeedReader::fullArticleExtractionUnavailableReason(); !reason.isEmpty()) {
    qApp->showGuiMessage(Notification::Event::GeneralEvent,
                         GuiMessage(tr("Fetch full article contents"), reason, QSystemTrayIcon::MessageIcon::Warning));
    return;
  }

  FormProgressWorker d(qApp->mainFormWidget());
  QList<Message> msgs = qlinq::from(articles)
    .where([this](const QModelIndex& idx) {
    return !data(idx.row(), MSG_MDL_URL_INDEX).toString().trimmed().isEmpty();
  })
    .select([this](const QModelIndex& idx) {
    return messageForRow(idx.row());
  })
    .toList();

  d.doWork<Message>(
    tr("Fetch full article contents"),
    true,
    msgs,
    [&](Message msg) {
    try {
      constexpr auto format = ArticleFetchFormat::ReadableHtml;
      msg.setFetchedContents(FeedReader::getFullArticle(feedById(msg.m_feedId), msg.m_url, format), format);
      QMetaObject::invokeMethod(this, [this, msg]() {
        updateSourceArticle(msg);
      }, Qt::QueuedConnection);
    }
    catch (const ApplicationException& ex) {
      qCriticalNN << LOGSEC_CORE << "Cannot fetch full article" << QUOTE_W_SPACE_DOT(ex.message());
    }
  },
    [](int progress) {
    return tr("Fetched %n article(s)...", nullptr, progress);
  });
}

void MessagesModel::switchBatchMessagesRead(const QModelIndexList& messages) {
  QStringList message_ids_read;
  message_ids_read.reserve(messages.size());

  QStringList message_ids_unread;
  message_ids_unread.reserve(messages.size());

  QList<Message> msgs_read;
  msgs_read.reserve(messages.size());

  QList<Message> msgs_unread;
  msgs_unread.reserve(messages.size());

  QModelIndexList changed_indices;
  changed_indices.reserve(messages.size());

  blockSignals(true);

  // Obtain IDs of all desired messages.
  for (const QModelIndex& message : messages) {
    const Message& msg = messageForRow(message.row());

    if (msg.m_isRead) {
      msgs_unread.append(msg);
      message_ids_unread.append(QString::number(msg.m_id));
    }
    else {
      msgs_read.append(msg);
      message_ids_read.append(QString::number(msg.m_id));
    }

    QModelIndex idx = index(message.row(), MSG_MDL_READ_INDEX);
    setData(idx, !msg.m_isRead);

    changed_indices.append(idx);
  }

  blockSignals(false);
  reloadChangedLayout(changed_indices, true);

  if (!msgs_read.isEmpty()) {
    m_selectedItem->account()->onBeforeSetMessagesRead(m_selectedItem, msgs_read, RootItem::ReadStatus::Read);

    qApp->database()->worker()->write([&](const QSqlDatabase& db) {
      DatabaseQueries::markMessagesReadUnread(db, message_ids_read, RootItem::ReadStatus::Read);
    });

    m_selectedItem->account()->onAfterSetMessagesRead(m_selectedItem, msgs_read, RootItem::ReadStatus::Read);
  }

  if (!msgs_unread.isEmpty()) {
    m_selectedItem->account()->onBeforeSetMessagesRead(m_selectedItem, msgs_unread, RootItem::ReadStatus::Unread);

    qApp->database()->worker()->write([&](const QSqlDatabase& db) {
      DatabaseQueries::markMessagesReadUnread(db, message_ids_unread, RootItem::ReadStatus::Unread);
    });

    m_selectedItem->account()->onAfterSetMessagesRead(m_selectedItem, msgs_unread, RootItem::ReadStatus::Unread);
  }
}

void MessagesModel::setBatchMessagesRead(const QModelIndexList& messages, RootItem::ReadStatus read) {
  QStringList message_ids;
  message_ids.reserve(messages.size());

  QList<Message> msgs;
  msgs.reserve(messages.size());

  QModelIndexList changed_indices;
  changed_indices.reserve(messages.size());

  blockSignals(true);

  // Obtain IDs of all desired messages.
  for (const QModelIndex& message : messages) {
    const Message& msg = messageForRow(message.row());

    msgs.append(msg);
    message_ids.append(QString::number(msg.m_id));

    QModelIndex idx = index(message.row(), MSG_MDL_READ_INDEX);
    setData(idx, int(read));

    changed_indices.append(idx);
  }

  blockSignals(false);
  reloadChangedLayout(changed_indices, true);

  m_selectedItem->account()->onBeforeSetMessagesRead(m_selectedItem, msgs, read);

  qApp->database()->worker()->write([&](const QSqlDatabase& db) {
    DatabaseQueries::markMessagesReadUnread(db, message_ids, read);
  });

  m_selectedItem->account()->onAfterSetMessagesRead(m_selectedItem, msgs, read);
}

bool MessagesModel::setBatchMessagesRestored(const QModelIndexList& messages) {
  QStringList message_ids;
  message_ids.reserve(messages.size());

  QList<Message> msgs;
  msgs.reserve(messages.size());

  QModelIndexList changed_indices;
  changed_indices.reserve(messages.size());

  blockSignals(true);

  // Obtain IDs of all desired messages.
  for (const QModelIndex& message : messages) {
    if (!canRestoreMessage(message)) {
      continue;
    }

    const Message& msg = messageForRow(message.row());

    msgs.append(msg);
    message_ids.append(QString::number(msg.m_id));

    QModelIndex idx = index(message.row(), MSG_MDL_DELETED_INDEX);
    setData(idx, 0);
    changed_indices.append(idx);

    idx = index(message.row(), MSG_MDL_PDELETED_INDEX);
    setData(idx, 0);
    changed_indices.append(idx);
  }

  blockSignals(false);

  if (message_ids.isEmpty()) {
    return false;
  }

  reloadChangedLayout(changed_indices, true);

  m_selectedItem->account()->onBeforeMessagesRestoredFromBin(m_selectedItem, msgs);

  qApp->database()->worker()->write([&](const QSqlDatabase& db) {
    DatabaseQueries::deleteOrRestoreMessagesToFromBin(db, message_ids, false);
  });

  m_selectedItem->account()->onAfterMessagesRestoredFromBin(m_selectedItem, msgs);
  emit messageDeletionStateChanged();
  return true;
}

void MessagesModel::markArticleDataReadUnread(bool read) {
  for (Message& msg : m_messages) {
    msg.m_isRead = read;
  }

  reloadWholeLayout();
}

QVariant MessagesModel::headerData(int section, Qt::Orientation orientation, int role) const {
  if (orientation != Qt::Orientation::Horizontal) {
    return QVariant();
  }

  switch (role) {
    case Qt::ItemDataRole::DisplayRole:
      // Display textual headers for all columns except "read" and
      // "important" and "has enclosures" columns.
      if (section != MSG_MDL_READ_INDEX && section != MSG_MDL_IMPORTANT_INDEX && section != MSG_MDL_SCORE_INDEX &&
          section != MSG_MDL_HAS_ENCLOSURES) {
        return m_headerData.at(section);
      }
      else {
        return QVariant();
      }

    case Qt::ItemDataRole::ToolTipRole:
      return m_tooltipData.at(section);

    case Qt::ItemDataRole::EditRole:
      return m_headerData.at(section);

    // Display icons for "read" and "important" columns.
    case Qt::ItemDataRole::DecorationRole: {
      switch (section) {
        case MSG_MDL_HAS_ENCLOSURES:
          return m_enclosuresIcon;

        case MSG_MDL_READ_INDEX:
          return m_readIcon;

        case MSG_MDL_IMPORTANT_INDEX:
          return m_favoriteIcon;

        case MSG_MDL_SCORE_INDEX:
          return m_scoreIcons.at(5);

        default:
          return QVariant();
      }
    }

    default:
      return QVariant();
  }
}
