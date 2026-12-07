// For license of this file, see <project-root-folder>/LICENSE.md.

#ifndef XMPPSERVICEROOT_H
#define XMPPSERVICEROOT_H

#include "src/xmppcategory.h"
#include "src/xmppfeed.h"

#include <librssguard/services/abstract/serviceroot.h>

class XmppNetwork;

class XmppServiceRoot : public ServiceRoot {
    Q_OBJECT

  public:
    explicit XmppServiceRoot(RootItem* parent = nullptr);

    virtual bool isSyncable() const;
    virtual bool canBeEdited() const;
    virtual void editItems(const QList<RootItem*>& items);
    virtual FormAccountDetails* accountSetupDialog() const;
    virtual void start(bool freshly_activated);
    virtual void stop();
    virtual QString code() const;
    virtual QList<QAction*> serviceMenu();
    QList<QAction*> feedContextActions(const QList<RootItem*>& selected_items,
                                      RootItem* focused_item,
                                      QObject& action_owner) override;
    virtual QString additionalTooltip() const;
    virtual bool supportsFeedAdding() const;
    virtual QVariantHash customDatabaseData() const;
    virtual void setCustomDatabaseData(const QVariantHash& data);
    virtual void aboutToBeginFeedFetching(const QList<Feed*>& feeds,
                                          const QHash<QString, QHash<ServiceRoot::BagOfMessages, QStringList>>&
                                            stated_messages,
                                          const QHash<QString, QStringList>& tagged_messages);
    virtual QList<Message> obtainNewMessages(Feed* feed,
                                             const QHash<ServiceRoot::BagOfMessages, QStringList>& stated_messages,
                                             const QHash<QString, QStringList>& tagged_messages);
    virtual bool wantsBaggedIdsOfExistingMessages() const;

    static XmppFeed* findFeed(RootItem* xmpp_root, const QString& service, const QString& node);
    static XmppFeed* findFeed(RootItem* xmpp_root, const QString& jid, XmppCategory::Type type);

    static XmppCategory* findCategory(RootItem* xmpp_root, XmppCategory::Type type);

    XmppNetwork* network() const;

  public slots:
    virtual void requestSyncIn();
    void onRealTimeArticleObtained(const QString& service,
                                   const QString& node,
                                   const Message& message,
                                   XmppFeed* feed = nullptr);

  private:
    void updateTitle();

  private:
    XmppNetwork* m_network;
    QAction* m_actReconnect;
};

inline XmppNetwork* XmppServiceRoot::network() const {
  return m_network;
}

#endif // XMPPSERVICEROOT_H
