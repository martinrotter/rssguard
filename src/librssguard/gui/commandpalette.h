// For license of this file, see <project-root-folder>/LICENSE.md.

#ifndef COMMANDPALETTE_H
#define COMMANDPALETTE_H

#include <memory>

#include <QObject>
#include <QStringList>

class FormMain;
class QAction;
class SearchListPopup;

class CommandPalette : public QObject {
  Q_OBJECT

  public:
    CommandPalette(FormMain& form, QAction& opener);
    ~CommandPalette() override;

    void open();

  private:
    struct Context;
    struct Entry;
    struct Session;

    Context captureContext() const;
    void collect(Session& session);
    void watch(Session& session);
    bool isAvailable(const Entry& entry) const;
    void refresh();
    void showResults(const QString& query, bool preserve_selection = false);
    void activate(int id);
    void togglePin(int id);

    FormMain& m_form;
    QAction& m_opener;
    SearchListPopup* m_popup;
    std::unique_ptr<Session> m_session;
    QStringList m_recent;
};

#endif // COMMANDPALETTE_H
