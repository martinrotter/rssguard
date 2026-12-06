// For license of this file, see <project-root-folder>/LICENSE.md.

#include "gui/actionmetadata.h"
#include "gui/commandsearch.h"

#include <QAction>
#include <QTest>
#include <QVariant>

class TestCommandSearch : public QObject {
    Q_OBJECT

  private slots:
    void stripsMnemonicsAndPreservesEscapedAmpersands();
    void ranksMatchesByTitleAliasContextAndSubsequence();
    void requiresAllTokensAcrossSearchableFields();
    void preservesProviderOrderForEmptyQuery();
    void punctuationAloneDoesNotMatchCommands();
    void breaksTiesByAvailabilityThenContextAndProviderOrder();
    void storesMetadataIndependentlyOfActionData();
};

void TestCommandSearch::stripsMnemonicsAndPreservesEscapedAmpersands() {
  QCOMPARE(CommandSearch::displayText(QStringLiteral("&Sync folders && labels…")),
           QStringLiteral("Sync folders & labels…"));
  QCOMPARE(CommandSearch::displayText(QStringLiteral("Tools && &Settings")), QStringLiteral("Tools & Settings"));
}

void TestCommandSearch::ranksMatchesByTitleAliasContextAndSubsequence() {
  CommandSearch::Index index;
  index.setCandidates({
    {1, QStringLiteral("Read every feed from remote sources here")},
    {2, QStringLiteral("Preferences"), {}, QStringLiteral("Refresh")},
    {3, QStringLiteral("Fetch metadata"), {QStringLiteral("refresh")}},
    {4, QStringLiteral("Force refresh")},
    {5, QStringLiteral("Refresh feeds")},
    {6, QStringLiteral("Refresh")},
    {7, QStringLiteral("Unrelated")}
  });

  QCOMPARE(index.matching(QStringLiteral(" REFRESH ")), QVector<int>({6, 5, 4, 3, 2, 1}));
}

void TestCommandSearch::requiresAllTokensAcrossSearchableFields() {
  CommandSearch::Index index;
  index.setCandidates({
    {1, QStringLiteral("Fetch metadata"), {QStringLiteral("refresh")}, QStringLiteral("Standard feeds")},
    {2, QStringLiteral("Compose email"), {QStringLiteral("write")}, QStringLiteral("Personal Gmail")},
    {3, QStringLiteral("Compose email"), {QStringLiteral("write")}, QStringLiteral("Work Gmail")}
  });

  QCOMPARE(index.matching(QStringLiteral("  Refresh – standard\tMetadata ")), QVector<int>({1}));
  QCOMPARE(index.matching(QStringLiteral("write email Work")), QVector<int>({3}));
  QCOMPARE(index.matching(QStringLiteral("fmd")), QVector<int>({1}));
  QVERIFY(index.matching(QStringLiteral("fd")).isEmpty());
  QVERIFY(index.matching(QStringLiteral("refresh work")).isEmpty());
}

void TestCommandSearch::preservesProviderOrderForEmptyQuery() {
  CommandSearch::Index index;
  index.setCandidates({
    {6, QStringLiteral("Synchronize folders"), {}, QString(), 0, false},
    {3, QStringLiteral("Fetch metadata"), {}, QString(), 10}
  });

  QCOMPARE(index.matching(QStringLiteral("  \t ")), QVector<int>({6, 3}));
  index.setCandidates({});
  QVERIFY(index.matching(QStringLiteral("fetch")).isEmpty());
}

void TestCommandSearch::punctuationAloneDoesNotMatchCommands() {
  CommandSearch::Index index;
  index.setCandidates({{1, QStringLiteral("Fetch metadata")}});
  QVERIFY(index.matching(QStringLiteral("?")).isEmpty());
  QVERIFY(index.matching(QStringLiteral("  … ")).isEmpty());
}

void TestCommandSearch::breaksTiesByAvailabilityThenContextAndProviderOrder() {
  CommandSearch::Index index;
  index.setCandidates({
    {1, QStringLiteral("Synchronize folders"), {}, QStringLiteral("Work Gmail"), 10, false},
    {2, QStringLiteral("Synchronize folders"), {}, QStringLiteral("Personal Gmail")},
    {3, QStringLiteral("Synchronize folders"), {}, QStringLiteral("Work Gmail"), 5},
    {4, QStringLiteral("Synchronize folders"), {}, QStringLiteral("Archive Gmail")}
  });

  QCOMPARE(index.matching(QStringLiteral("sync folders")), QVector<int>({3, 2, 4, 1}));
}

void TestCommandSearch::storesMetadataIndependentlyOfActionData() {
  QAction action;
  action.setObjectName(QStringLiteral("m_actionClearItems"));
  action.setData(42);
  QVERIFY(ActionMetadata::get(action).id.isEmpty());

  const ActionMetadata metadata{
    QStringLiteral("clear-items"),
    QStringLiteral("Clear feeds"),
    {QStringLiteral("delete")},
    ActionCategory::Feeds,
    ActionScope::FeedSelection,
    ActionTone::Destructive
  };
  ActionMetadata::set(action, metadata);
  const ActionMetadata result = ActionMetadata::get(action);
  QCOMPARE(result.id, metadata.id);
  QCOMPARE(result.titleOverride, metadata.titleOverride);
  QCOMPARE(result.keywords, metadata.keywords);
  QCOMPARE(result.category, metadata.category);
  QCOMPARE(result.scope, metadata.scope);
  QCOMPARE(result.tone, metadata.tone);
  QCOMPARE(action.data().toInt(), 42);
  QCOMPARE(action.objectName(), QStringLiteral("m_actionClearItems"));
}

QTEST_MAIN(TestCommandSearch)

#include "test_commandsearch.moc"
