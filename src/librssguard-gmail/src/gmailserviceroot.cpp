// For license of this file, see <project-root-folder>/LICENSE.md.

#include "src/gmailserviceroot.h"

#include "src/definitions.h"
#include "src/gmailentrypoint.h"
#include "src/gmailnetworkfactory.h"
#include "src/gui/emailpreviewer.h"
#include "src/gui/formaddeditemail.h"
#include "src/gui/formeditgmailaccount.h"

#include <librssguard/database/databasequeries.h>
#include <librssguard/exceptions/feedfetchexception.h>
#include <librssguard/gui/actionmetadata.h>
#include <librssguard/miscellaneous/application.h>
#include <librssguard/miscellaneous/iconfactory.h>
#include <librssguard/network-web/oauth2service.h>
#include <librssguard/services/abstract/labelsnode.h>

#include <QScopedPointer>

GmailServiceRoot::GmailServiceRoot(RootItem* parent)
  : ServiceRoot(parent), m_network(new GmailNetworkFactory(this)) {
  m_network->setService(this);
  setIcon(GmailEntryPoint().icon());
}

GmailServiceRoot::~GmailServiceRoot() {
  if (!m_emailPreview.isNull()) {
    m_emailPreview->deleteLater();
  }
}

void GmailServiceRoot::updateTitle() {
  setTitle(TextFactory::extractUsernameFromEmail(m_network->username()) + QSL(" (Gmail)"));
}

QList<GmailRecipient> GmailServiceRoot::getAllGmailRecipients(const QSqlDatabase& db) {
  int account_id = accountId();
  SqlQuery q(db);
  QList<GmailRecipient> rec;

  q.prepare(QSL("SELECT msg.author, msg.custom_id "
                "FROM Messages msg "
                "INNER JOIN ( "
                "  SELECT author, MAX(id) AS id "
                "  FROM Messages "
                "  WHERE account_id = :account_id AND author IS NOT NULL AND author <> '' AND custom_id IS NOT NULL "
                "    AND custom_id <> '' "
                "  GROUP BY author "
                ") latest ON latest.id = msg.id "
                "ORDER BY LOWER(msg.author);"));
  q.bindValue(QSL(":account_id"), account_id);
  q.exec();

  while (q.next()) {
    rec.append({q.value(0).toString(), q.value(1).toString()});
  }

  return rec;
}

void GmailServiceRoot::writeNewEmail() {
  FormAddEditEmail(this, qApp->mainFormWidget()).show(FormAddEditEmail::Mode::SendNew);
}

QVariantHash GmailServiceRoot::customDatabaseData() const {
  QVariantHash data = ServiceRoot::customDatabaseData();

  data[QSL("username")] = m_network->username();
  data[QSL("batch_size")] = m_network->batchSize();
  data[QSL("download_only_unread")] = m_network->downloadOnlyUnreadMessages();
  data[QSL("client_id")] = m_network->oauth()->clientId();
  data[QSL("client_secret")] = m_network->oauth()->clientSecret();
  data[QSL("refresh_token")] = m_network->oauth()->refreshToken();
  data[QSL("redirect_uri")] = m_network->oauth()->redirectUrl();

  return data;
}

void GmailServiceRoot::setCustomDatabaseData(const QVariantHash& data) {
  ServiceRoot::setCustomDatabaseData(data);

  m_network->setUsername(data[QSL("username")].toString());
  m_network->setBatchSize(data[QSL("batch_size")].toInt());
  m_network->setDownloadOnlyUnreadMessages(data[QSL("download_only_unread")].toBool());
  m_network->oauth()->setClientId(data[QSL("client_id")].toString());
  m_network->oauth()->setClientSecret(data[QSL("client_secret")].toString());
  m_network->oauth()->setRefreshToken(data[QSL("refresh_token")].toString());
  m_network->oauth()->setRedirectUrl(data[QSL("redirect_uri")].toString(), true);
}

QList<Message> GmailServiceRoot::obtainNewMessages(Feed* feed,
                                                   const QHash<ServiceRoot::BagOfMessages, QStringList>&
                                                   stated_messages,
                                                   const QHash<QString, QStringList>& tagged_messages) {
  Q_UNUSED(tagged_messages)

  Feed::Status error = Feed::Status::Normal;
  QList<Message> messages = network()->messages(feed, stated_messages, error, networkProxy());

  if (error != Feed::Status::NewMessages && error != Feed::Status::Normal) {
    throw FeedFetchException(error);
  }

  return messages;
}

bool GmailServiceRoot::wantsBaggedIdsOfExistingMessages() const {
  return true;
}

CustomMessagePreviewer* GmailServiceRoot::customMessagePreviewer() {
  if (m_emailPreview.isNull()) {
    m_emailPreview = new EmailPreviewer(this);
  }

  return m_emailPreview.data();
}

void GmailServiceRoot::requestSyncIn() {
  startSyncInTask([this]() -> RootItem* {
    QScopedPointer<RootItem> root(new RootItem());
    Feed* inbox = new Feed(tr("Inbox"),
                           QSL(GMAIL_SYSTEM_LABEL_INBOX),
                           qApp->icons()->fromTheme(QSL("mail-inbox"), QSL("mail-inbox-symbolic")),
                           root.data());

    inbox->setKeepOnTop(true);

    root->appendChild(inbox);
    root->appendChild(new Feed(tr("Sent"),
                               QSL(GMAIL_SYSTEM_LABEL_SENT),
                               qApp->icons()->fromTheme(QSL("mail-sent")),
                               root.data()));
    root->appendChild(new Feed(tr("Drafts"),
                               QSL(GMAIL_SYSTEM_LABEL_DRAFT),
                               qApp->icons()->fromTheme(QSL("gtk-edit")),
                               root.data()));
    root->appendChild(new Feed(tr("Spam"),
                               QSL(GMAIL_SYSTEM_LABEL_SPAM),
                               qApp->icons()->fromTheme(QSL("mail-mark-junk")),
                               root.data()));

    auto* lblroot = new LabelsNode(root.data());
    auto labels = m_network->labels(true, networkProxy());

    lblroot->setChildItems(labels);
    root->appendChild(lblroot);

    return root.take();
  });
}

QList<QAction*> GmailServiceRoot::messageContextActions(const QList<Message>& selected_messages,
                                                        QObject& action_owner) {
  if (selected_messages.size() != 1 || selected_messages.first().m_accountId != accountId()) {
    return {};
  }

  auto* reply = new QAction(qApp->icons()->fromTheme(QSL("mail-reply-sender")),
                            tr("Reply to this e-mail message"),
                            &action_owner);
  ActionMetadata::set(*reply,
                      {QSL("reply-email"),
                       tr("Reply to email"),
                       {tr("respond"), tr("reply to message")},
                       ActionCategory::Articles,
                       ActionScope::ArticleSelection});
  connect(reply, &QAction::triggered, this, [this, message = selected_messages.first()]() {
    FormAddEditEmail(this, qApp->mainFormWidget()).show(FormAddEditEmail::Mode::Reply, message);
  });
  return {reply};
}

QList<QAction*> GmailServiceRoot::serviceMenu() {
  if (m_serviceMenu.isEmpty()) {
    ServiceRoot::serviceMenu();

    QAction* act_new_email =
      new QAction(qApp->icons()->fromTheme(QSL("mail-message-new")), tr("Write new e-mail message"), this);
    ActionMetadata::set(*act_new_email,
                        {QSL("compose-email"),
                         tr("Compose email"),
                         {tr("new email"), tr("write email")},
                         ActionCategory::Accounts,
                         ActionScope::Account,
                         ActionTone::Normal,
                         true});

    connect(act_new_email, &QAction::triggered, this, &GmailServiceRoot::writeNewEmail);
    m_serviceMenu.append(act_new_email);
  }

  return m_serviceMenu;
}

bool GmailServiceRoot::isSyncable() const {
  return true;
}

bool GmailServiceRoot::canBeEdited() const {
  return true;
}

FormAccountDetails* GmailServiceRoot::accountSetupDialog() const {
  return new FormEditGmailAccount(qApp->mainFormWidget());
}

void GmailServiceRoot::editItems(const QList<RootItem*>& items) {
  if (items.first()->kind() == RootItem::Kind::ServiceRoot) {
    QScopedPointer<FormEditGmailAccount> p(qobject_cast<FormEditGmailAccount*>(accountSetupDialog()));

    p->addEditAccount(this);
    return;
  }

  ServiceRoot::editItems(items);
}

bool GmailServiceRoot::supportsFeedAdding() const {
  return false;
}

bool GmailServiceRoot::supportsCategoryAdding() const {
  return false;
}

void GmailServiceRoot::start(bool freshly_activated) {
  if (!freshly_activated) {
    DatabaseQueries::loadRootFromDatabase<Category, Feed>(this);
  }

  updateTitle();

  if (getSubTreeFeeds().isEmpty()) {
    m_network->oauth()->login([this]() {
      requestSyncIn();
    });
  }
  else {
    auto chi = childItems();

    for (RootItem* feed : std::as_const(chi)) {
      if (feed->customId() == QL1S(GMAIL_SYSTEM_LABEL_INBOX)) {
        feed->setKeepOnTop(true);
      }
    }

    m_network->oauth()->login();
  }
}

QString GmailServiceRoot::code() const {
  return GmailEntryPoint().code();
}

QString GmailServiceRoot::additionalTooltip() const {
  return tr("Authentication status: %1\n"
            "Login tokens expiration: %2")
         .arg(network()->oauth()->isFullyLoggedIn() ? tr("logged-in") : tr("NOT logged-in"),
              network()->oauth()->tokensExpireIn().isValid() ? network()->oauth()->tokensExpireIn().toString()
                                                               : QSL("-")) +
         QSL("\n\n") + ServiceRoot::additionalTooltip();
}

bool GmailServiceRoot::saveAllCachedData() {
  bool saved = true;
  auto msg_cache = takeMessageCache();
  QMapIterator<RootItem::ReadStatus, QStringList> i(msg_cache.m_cachedStatesRead);

  // Save the actual data read/unread.
  while (i.hasNext()) {
    i.next();
    auto key = i.key();
    QStringList ids = i.value();

    if (!ids.isEmpty()) {
      if (network()->markMessagesRead(key, ids, networkProxy()) != QNetworkReply::NetworkError::NoError) {
        saved = false;
        addMessageStatesToCache(ids, key);
      }
    }
  }

  QMapIterator<RootItem::Importance, QList<Message> > j(msg_cache.m_cachedStatesImportant);

  // Save the actual data important/not important.
  while (j.hasNext()) {
    j.next();
    auto key = j.key();
    QList<Message> messages = j.value();

    if (!messages.isEmpty()) {
      QStringList custom_ids = customIDsOfMessages(messages);

      if (network()->markMessagesStarred(key, custom_ids, networkProxy()) != QNetworkReply::NetworkError::NoError) {
        saved = false;
        addMessageStatesToCache(messages, key);
      }
    }
  }

  QMapIterator<QString, QStringList> k(msg_cache.m_cachedLabelAssignments);

  // Assign label for these messages.
  while (k.hasNext()) {
    k.next();
    auto label_custom_id = k.key();
    QStringList messages = k.value();

    if (!messages.isEmpty()) {
      auto res = network()->batchModify(label_custom_id, messages, true, networkProxy());

      if (res != QNetworkReply::NetworkError::NoError) {
        qCriticalNN << LOGSEC_FEEDLY << "Failed to synchronize tag assignments with error:" << QUOTE_W_SPACE(res);

        saved = false;
        addLabelsAssignmentsToCache(messages, label_custom_id, true);
      }
    }
  }

  QMapIterator<QString, QStringList> l(msg_cache.m_cachedLabelDeassignments);

  // Remove label from these messages.
  while (l.hasNext()) {
    l.next();
    auto label_custom_id = l.key();
    QStringList messages = l.value();

    if (!messages.isEmpty()) {
      auto res = network()->batchModify(label_custom_id, messages, false, networkProxy());

      if (res != QNetworkReply::NetworkError::NoError) {
        qCriticalNN << LOGSEC_FEEDLY << "Failed to synchronize tag deassignments with error:" << QUOTE_W_SPACE(res);

        saved = false;
        addLabelsAssignmentsToCache(messages, label_custom_id, false);
      }
    }
  }

  return saved;
}

bool GmailServiceRoot::displaysEnclosures() const {
  return false;
}

ServiceRoot::LabelOperation GmailServiceRoot::supportedLabelOperations() const {
  return ServiceRoot::LabelOperation::Synchronised;
}

GmailNetworkFactory* GmailServiceRoot::network() const {
  return m_network;
}
