// For license of this file, see <project-root-folder>/LICENSE.md.

#include "core/messagesproxymodel.h"

#include "core/messagesmodel.h"
#include "definitions/globals.h"
#include "miscellaneous/regexfactory.h"
#include "miscellaneous/textfactory.h"

#include <QTimer>

namespace {
  bool datesAreInSameIsoWeek(const QDate& first, const QDate& second) {
    int first_week_year;
    int second_week_year;

    return first.weekNumber(&first_week_year) == second.weekNumber(&second_week_year) &&
           first_week_year == second_week_year;
  }
} // namespace

MessagesProxyModel::MessagesProxyModel(MessagesModel* source_model, QObject* parent)
  : FilteringProxyModel(parent), m_sourceModel(source_model), m_filter(MessageListFilter::NoFiltering) {
  setObjectName(QSL("MessagesProxyModel"));

  initializeFilters();

  setSortRole(Qt::ItemDataRole::EditRole);
  setSortCaseSensitivity(Qt::CaseSensitivity::CaseInsensitive);

  setFilterKeyColumn(-1);
  setFilterRole(Qt::ItemDataRole::EditRole);

  setDynamicSortFilter(false);
  setSourceModel(m_sourceModel);
}

MessagesProxyModel::~MessagesProxyModel() {
  qDebugNN << LOGSEC_MESSAGEMODEL << "Destroying MessagesProxyModel instance.";
}

void MessagesProxyModel::initializeFilters() {
  m_filters[MessageListFilter::ShowUnread] = [this](int msg_row_index) {
    return !m_sourceModel->data(msg_row_index, MSG_MDL_READ_INDEX, Qt::ItemDataRole::EditRole).toBool();
  };

  m_filters[MessageListFilter::ShowRead] = [this](int msg_row_index) {
    return m_sourceModel->data(msg_row_index, MSG_MDL_READ_INDEX, Qt::ItemDataRole::EditRole).toBool();
  };

  m_filters[MessageListFilter::ShowImportant] = [this](int msg_row_index) {
    return m_sourceModel->data(msg_row_index, MSG_MDL_IMPORTANT_INDEX, Qt::ItemDataRole::EditRole).toBool();
  };

  m_filters[MessageListFilter::ShowToday] = [this](int msg_row_index) {
    const QDateTime current_dt = QDateTime::currentDateTime();
    const QDate current_d = current_dt.date();
    const QDateTime msg_created =
      m_sourceModel->data(msg_row_index, MSG_MDL_DCREATED_INDEX, Qt::ItemDataRole::EditRole).toDateTime();

    return current_d.startOfDay() <= msg_created && msg_created <= current_d.endOfDay();
  };

  m_filters[MessageListFilter::ShowYesterday] = [this](int msg_row_index) {
    const QDateTime current_dt = QDateTime::currentDateTime();
    const QDate current_d = current_dt.date();
    const QDateTime msg_created =
      m_sourceModel->data(msg_row_index, MSG_MDL_DCREATED_INDEX, Qt::ItemDataRole::EditRole).toDateTime();

    return current_d.addDays(-1).startOfDay() <= msg_created && msg_created <= current_d.addDays(-1).endOfDay();
  };

  m_filters[MessageListFilter::ShowLast24Hours] = [this](int msg_row_index) {
    const QDateTime current_dt = QDateTime::currentDateTime();
    const QDateTime msg_created =
      m_sourceModel->data(msg_row_index, MSG_MDL_DCREATED_INDEX, Qt::ItemDataRole::EditRole).toDateTime();

    return current_dt.addSecs(-24 * 60 * 60) <= msg_created && msg_created <= current_dt;
  };

  m_filters[MessageListFilter::ShowLast48Hours] = [this](int msg_row_index) {
    const QDateTime current_dt = QDateTime::currentDateTime();
    const QDateTime msg_created =
      m_sourceModel->data(msg_row_index, MSG_MDL_DCREATED_INDEX, Qt::ItemDataRole::EditRole).toDateTime();

    return current_dt.addSecs(-48 * 60 * 60) <= msg_created && msg_created <= current_dt;
  };

  m_filters[MessageListFilter::ShowThisWeek] = [this](int msg_row_index) {
    const QDate current_date = QDateTime::currentDateTime().date();
    const QDateTime message_created =
      m_sourceModel->data(msg_row_index, MSG_MDL_DCREATED_INDEX, Qt::ItemDataRole::EditRole).toDateTime();

    return datesAreInSameIsoWeek(current_date, message_created.toLocalTime().date());
  };

  m_filters[MessageListFilter::ShowLastWeek] = [this](int msg_row_index) {
    const QDate last_week_date = QDateTime::currentDateTime().date().addDays(-7);
    const QDateTime message_created =
      m_sourceModel->data(msg_row_index, MSG_MDL_DCREATED_INDEX, Qt::ItemDataRole::EditRole).toDateTime();

    return datesAreInSameIsoWeek(last_week_date, message_created.toLocalTime().date());
  };

  m_filters[MessageListFilter::ShowOnlyWithAttachments] = [this](int msg_row_index) {
    const bool msg_has_enclosures =
      m_sourceModel->data(msg_row_index, MSG_MDL_HAS_ENCLOSURES, Qt::ItemDataRole::EditRole).toBool();

    return msg_has_enclosures;
  };

  m_filters[MessageListFilter::ShowOnlyWithScore] = [this](int msg_row_index) {
    const double msg_score =
      m_sourceModel->data(msg_row_index, MSG_MDL_SCORE_INDEX, Qt::ItemDataRole::EditRole).toDouble();

    return msg_score > MSG_SCORE_MIN;
  };

  using Kind = Message::ContentsKind;
  const auto add_content_kind = [this](MessageListFilter filter, Kind kind) {
    m_filters[filter] = [this, kind](int row) {
      return m_sourceModel->messageForRow(row).m_contentsKind == kind;
    };
  };
  add_content_kind(MessageListFilter::ShowOriginalContents, Kind::Original);
  add_content_kind(MessageListFilter::ShowAdjustedContents, Kind::Adjusted);
  add_content_kind(MessageListFilter::ShowFetchedHtml, Kind::FetchedHtml);
  add_content_kind(MessageListFilter::ShowFetchedText, Kind::FetchedText);
  add_content_kind(MessageListFilter::ShowFetchedRaw, Kind::FetchedRaw);
  m_filters[MessageListFilter::ShowFetchedContents] = [this](int row) {
    const auto kind = m_sourceModel->messageForRow(row).m_contentsKind;
    return kind == Kind::FetchedHtml || kind == Kind::FetchedText || kind == Kind::FetchedRaw;
  };
}

bool MessagesProxyModel::filterAcceptsMessage(int msg_row_index) const {
  if (m_filter == MessageListFilter::NoFiltering) {
    return true;
  }
  else if (m_sourceModel->additionalArticleId() > 0 &&
           m_sourceModel->data(msg_row_index, MSG_MDL_ID_INDEX, Qt::ItemDataRole::EditRole).toInt() ==
           m_sourceModel->additionalArticleId()) {
    return true;
  }

  return matchesSelectedFilters(m_filter, m_filters, msg_row_index);
}

QModelIndex MessagesProxyModel::nextUnreadIndex(int current_row, int excluded_article_id) const {
  const auto next = firstUnreadIndex(current_row + 1, rowCount() - 1, excluded_article_id);

  if (next.isValid() || current_row <= 0) {
    return next;
  }

  return firstUnreadIndex(0, current_row - 1, excluded_article_id);
}

QModelIndex MessagesProxyModel::firstUnreadIndex(int first_row, int last_row, int excluded_article_id) const {
  for (int row = first_row; row <= last_row; ++row) {
    const auto proxy_index = index(row, MSG_MDL_READ_INDEX);
    const auto& article = m_sourceModel->messageForRow(mapToSource(proxy_index).row());

    if (!article.m_isRead && article.m_id != excluded_article_id) {
      return proxy_index;
    }
  }

  return {};
}

bool MessagesProxyModel::lessThan(const QModelIndex& left, const QModelIndex& right) const {
  Q_UNUSED(left)
  Q_UNUSED(right)

  // NOTE: Comparisons are done by SQL server itself, not client-side.
  return false;
}

bool MessagesProxyModel::filterAcceptsRow(int source_row, const QModelIndex& source_parent) const {
  // We want to show only regexped messages when "all" should be visible
  // and we want to show only regexped AND unread messages when unread should be visible.
  //
  // But also, we want to see messages which have their dirty states cached, because
  // otherwise they would just disappear from the list for example when batch marked as read
  // which is distracting.
  //
  // The cheap check of article state goes first, the text search is run for the remaining articles only.
  return filterAcceptsMessage(source_row) && searchAcceptsRow(source_row, source_parent);
}

bool MessagesProxyModel::searchAcceptsRow(int source_row, const QModelIndex& source_parent) const {
#if QT_VERSION_MAJOR == 5
  // Qt 5 keeps wildcard and fixed string patterns in a form which cannot be used here.
  return QSortFilterProxyModel::filterAcceptsRow(source_row, source_parent);
#else
  const int key_column = filterKeyColumn();

  if ((key_column != -1 && key_column != MSG_MDL_TITLE_INDEX) || filterRole() != Qt::ItemDataRole::EditRole) {
    return QSortFilterProxyModel::filterAcceptsRow(source_row, source_parent);
  }

  const QRegularExpression expression = filterRegularExpression();

  if (expression.pattern().isEmpty()) {
    return true;
  }

  if (!expression.isValid()) {
    return false;
  }

  // This gives the same result as matching the text of every column of the article,
  // but the texts of the article are matched directly, without conversions, and first,
  // as they are what is usually searched for.
  const Message& msg = m_sourceModel->messageForRow(source_row);

  if (msg.m_title.contains(expression)) {
    return true;
  }

  if (key_column == MSG_MDL_TITLE_INDEX) {
    return false;
  }

  if (msg.m_contents.contains(expression) || msg.m_url.contains(expression) || msg.m_author.contains(expression) ||
      msg.m_feedTitle.contains(expression) || msg.m_customId.contains(expression) ||
      msg.m_customData.contains(expression)) {
    return true;
  }

  // The other columns hold numbers, flags and dates, their text form is matched too.
  const int column_count = m_sourceModel->columnCount();

  for (int column = 0; column < column_count; column++) {
    switch (column) {
      case MSG_MDL_TITLE_INDEX:
      case MSG_MDL_CONTENTS_INDEX:
      case MSG_MDL_URL_INDEX:
      case MSG_MDL_AUTHOR_INDEX:
      case MSG_MDL_FEED_TITLE_INDEX:
      case MSG_MDL_CUSTOM_ID_INDEX:
      case MSG_MDL_CUSTOM_DATA_INDEX:
        break;

      default:
        if (m_sourceModel->data(source_row, column, Qt::ItemDataRole::EditRole).toString().contains(expression)) {
          return true;
        }

        break;
    }
  }

  return false;
#endif
}

void MessagesProxyModel::setMessageListFilter(MessageListFilter filter, FilterMatchMode mode) {
  m_filter = filter;
  setFilterMatchMode(mode);
  scheduleFilteredOutItemsRefresh();
  // m_sourceModel->setAdditionalArticleId(0);
}

QModelIndexList MessagesProxyModel::mapListFromSource(const QModelIndexList& indexes, bool deep) const {
  QModelIndexList mapped_indexes;

  for (const QModelIndex& index : indexes) {
    if (deep) {
      // Construct new source index.
      mapped_indexes << mapFromSource(m_sourceModel->index(index.row(), index.column()));
    }
    else {
      mapped_indexes << mapFromSource(index);
    }
  }

  return mapped_indexes;
}

QModelIndexList MessagesProxyModel::match(const QModelIndex& start,
                                          int role,
                                          const QVariant& entered_value,
                                          int hits,
                                          Qt::MatchFlags flags) const {
  QModelIndexList result;
  const int match_type = flags & 0x0F;
  const Qt::CaseSensitivity case_sensitivity = Qt::CaseSensitivity::CaseInsensitive;
  const bool wrap = Globals::hasFlag(flags, Qt::MatchFlag::MatchWrap);
  const bool all_hits = (hits == -1);
  const QString entered_text = match_type == Qt::MatchFlag::MatchExactly ? QString() : entered_value.toString();
  QRegularExpression regular_expression;
  int from = start.row();
  int to = rowCount();

  switch (match_type) {
#if QT_VERSION >= 0x050F00 // Qt >= 5.15.0
    case Qt::MatchFlag::MatchRegularExpression:
#else
    case Qt::MatchFlag::MatchRegExp:
#endif
      regular_expression = QRegularExpression(entered_text,
                                              QRegularExpression::PatternOption::CaseInsensitiveOption |
                                              QRegularExpression::PatternOption::UseUnicodePropertiesOption);
      break;

    case Qt::MatchWildcard:
      regular_expression = QRegularExpression(RegexFactory::wildcardToRegularExpression(entered_text),
                                              QRegularExpression::PatternOption::CaseInsensitiveOption |
                                              QRegularExpression::PatternOption::UseUnicodePropertiesOption);
      break;

    default:
      break;
  }

  for (int i = 0; (wrap && i < 2) || (!wrap && i < 1); i++) {
    for (int r = from; (r < to) && (all_hits || result.count() < hits); r++) {
      QModelIndex idx = index(r, start.column());

      if (!idx.isValid()) {
        continue;
      }

      QVariant item_value = m_sourceModel->data(mapToSource(idx).row(), MSG_MDL_TITLE_INDEX, role);

      // QVariant based matching.
      if (match_type == Qt::MatchFlag::MatchExactly) {
        if (entered_value == item_value) {
          result.append(idx);
        }
      }
      // QString based matching.
      else {
        QString item_text = item_value.toString();

        switch (match_type) {
#if QT_VERSION >= 0x050F00 // Qt >= 5.15.0
          case Qt::MatchFlag::MatchRegularExpression:
#else
          case Qt::MatchFlag::MatchRegExp:
#endif

            if (regular_expression.match(item_text).hasMatch()) {
              result.append(idx);
            }

            break;

          case Qt::MatchWildcard:
            if (regular_expression.match(item_text).hasMatch()) {
              result.append(idx);
            }

            break;

          case Qt::MatchStartsWith:
            if (item_text.startsWith(entered_text, case_sensitivity)) {
              result.append(idx);
            }

            break;

          case Qt::MatchEndsWith:
            if (item_text.endsWith(entered_text, case_sensitivity)) {
              result.append(idx);
            }

            break;

          case Qt::MatchFixedString:
            if (item_text.compare(entered_text, case_sensitivity) == 0) {
              result.append(idx);
            }

            break;

          case Qt::MatchContains:
          default:
            if (item_text.contains(entered_text, case_sensitivity)) {
              result.append(idx);
            }

            break;
        }
      }
    }

    // Prepare for the next iteration.
    from = 0;
    to = start.row();
  }

  return result;
}

bool MessagesProxyModel::hasChildren(const QModelIndex& parent) const {
  const QModelIndex source_idx = mapToSource(parent);
  return sourceModel()->hasChildren(source_idx);
}

void MessagesProxyModel::sort(int column, Qt::SortOrder order) {
  // NOTE: Ignore here, sort is done elsewhere (server-side).
  Q_UNUSED(column)
  Q_UNUSED(order)
}

QModelIndexList MessagesProxyModel::mapListToSource(const QModelIndexList& indexes) const {
  QModelIndexList source_indexes;
  source_indexes.reserve(indexes.size());

  for (const QModelIndex& index : indexes) {
    source_indexes << mapToSource(index);
  }

  return source_indexes;
}
