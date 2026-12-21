// For license of this file, see <project-root-folder>/LICENSE.md.

#ifndef FORMADDEDITEMAIL_H
#define FORMADDEDITEMAIL_H

#include "ui_formaddeditemail.h"

#include <librssguard/core/message.h>

#include <optional>

#include <QDialog>
#include <QStandardItemModel>

class GmailServiceRoot;
class EmailRecipientControl;

class FormAddEditEmail : public QDialog {
  Q_OBJECT

  public:
    enum class Mode {
      SendNew,
      Reply,
      Forward
    };

    explicit FormAddEditEmail(GmailServiceRoot* root, QWidget* parent = nullptr);

    void show(Mode mode, std::optional<Message> original_message = std::nullopt);

  private slots:
    void removeRecipientRow();
    void onOkClicked();

  private:
    EmailRecipientControl* addRecipientRow(const QString& recipient = QString());
    QString messageHeader(Mode mode, const Message& original_message);
    QList<EmailRecipientControl*> recipientControls() const;
    QString recipientAddress(EmailRecipientControl* ctrl);
    void resolveRecipientFromMetadata(EmailRecipientControl* ctrl,
                                      const QString& message_custom_id,
                                      const QString& fallback_recipient);
    void updateRecipientInCompleterModel(const QString& message_custom_id, const QString& recipient);

  private:
    GmailServiceRoot* m_root;
    Ui::FormAddEditEmail m_ui;
    QList<EmailRecipientControl*> m_recipientControls;
    std::optional<Message> m_originalMessage;
    QStandardItemModel m_possibleRecipientsModel;
};

#endif // FORMADDEDITEMAIL_H
