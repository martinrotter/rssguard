// For license of this file, see <project-root-folder>/LICENSE.md.

#ifndef COMMANDSEARCH_H
#define COMMANDSEARCH_H

#include <QStringList>
#include <QVector>

namespace CommandSearch {
  struct Candidate {
    int id = 0;
    QString title;
    QStringList keywords;
    QString context;
    int contextPriority = 0;
    bool enabled = true;
  };

  QString displayText(const QString& action_text);

  class Index {
    public:
      void setCandidates(const QVector<Candidate>& candidates);
      QVector<int> matching(const QString& query) const;

    private:
      struct IndexedCandidate {
        int id;
        QString title;
        QStringList titleWords;
        QStringList keywords;
        QString context;
        int contextPriority;
        bool enabled;
      };

      QVector<IndexedCandidate> m_candidates;
  };
} // namespace CommandSearch

#endif // COMMANDSEARCH_H
