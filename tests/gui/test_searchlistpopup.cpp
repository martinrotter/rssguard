// For license of this file, see <project-root-folder>/LICENSE.md.

#include "gui/reusable/searchlistpopup.h"

#include <utility>

#include <QApplication>
#include <QInputMethodEvent>
#include <QLineEdit>
#include <QListView>
#include <QScreen>
#include <QSignalSpy>
#include <QTest>

namespace {
  SearchListPopup::Row row(int id, const QString& title, const QString& section = {}, bool enabled = true) {
    SearchListPopup::Row entry;
    entry.id = id;
    entry.title = title;
    entry.section = section;
    entry.enabled = enabled;
    return entry;
  }

  QRect anchorAt(const QPoint& point = QGuiApplication::primaryScreen()->availableGeometry().center()) {
    return QRect(point, QSize(1, 1));
  }
} // namespace

class TestSearchListPopup : public QObject {
    Q_OBJECT

  private slots:
    void activatesEnabledRowsWithKeyboardAndMouse();
    void resetsQueryAndPreservesPreparedRows();
    void doesNotActivateDuringInputMethodComposition();
    void fitsOnScreen();
};

void TestSearchListPopup::activatesEnabledRowsWithKeyboardAndMouse() {
  SearchListPopup popup;
  const QVector<SearchListPopup::Row> rows{row(1, QStringLiteral("Fetch feed"), QStringLiteral("Feeds")),
                                          row(2, QStringLiteral("Remove feed"), QStringLiteral("Feeds"), false),
                                          row(3, QStringLiteral("Read article"), QStringLiteral("Articles"))};
  popup.setRows(rows);
  QSignalSpy activated(&popup, &SearchListPopup::activationRequested);
  QSignalSpy dismissed(&popup, &SearchListPopup::dismissed);
  connect(&popup, &SearchListPopup::activationRequested, &popup, &SearchListPopup::closeForActivation);

  popup.openAt(anchorAt(), QStringLiteral("Search"), QStringLiteral("Current selection"));
  auto* edit = popup.findChild<QLineEdit*>();
  auto* view = popup.findChild<QListView*>();
  QVERIFY(edit != nullptr && view != nullptr);
  QCOMPARE(view->model()->rowCount(), 5);
  QCOMPARE(popup.selectedId().value_or(-1), 1);
  QCOMPARE(popup.styleSheet(), QString());
  QCOMPARE(edit->styleSheet(), QString());
  QCOMPARE(view->styleSheet(), QString());

  QTest::keyClick(edit, Qt::Key_Down);
  QCOMPARE(popup.selectedId().value_or(-1), 3);
  QTest::keyClick(edit, Qt::Key_Up);
  QCOMPARE(popup.selectedId().value_or(-1), 1);
  QTest::keyClick(edit, Qt::Key_Return);
  QCOMPARE(activated.count(), 1);
  QCOMPARE(activated.takeFirst().first().toInt(), 1);
  QCOMPARE(dismissed.count(), 1);
  QCOMPARE(dismissed.takeFirst().first().value<SearchListPopup::Dismissal>(),
           SearchListPopup::Dismissal::Activation);

  popup.openAt(anchorAt(), QStringLiteral("Search"), {});
  const auto disabled_item = view->model()->index(2, 0);
  QVERIFY(view->visualRect(disabled_item).isValid());
  QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->visualRect(disabled_item).center());
  QCOMPARE(activated.count(), 0);

  const auto enabled_item = view->model()->index(4, 0);
  QVERIFY(view->visualRect(enabled_item).isValid());
  QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->visualRect(enabled_item).center());
  QCOMPARE(activated.count(), 1);
  QCOMPARE(activated.takeFirst().first().toInt(), 3);
}

void TestSearchListPopup::resetsQueryAndPreservesPreparedRows() {
  SearchListPopup popup;
  popup.setRows({row(8, QStringLiteral("Settings"))});
  popup.openAt(anchorAt(), QStringLiteral("Search"), {});
  auto* edit = popup.findChild<QLineEdit*>();
  QVERIFY(edit != nullptr);
  QSignalSpy changed(&popup, &SearchListPopup::queryChanged);
  QSignalSpy dismissed(&popup, &SearchListPopup::dismissed);

  QTest::keyClicks(edit, QStringLiteral("feed"));
  QCOMPARE(popup.query(), QStringLiteral("feed"));
  QCOMPARE(changed.last().first().toString(), popup.query());
  QTest::keyClick(edit, Qt::Key_Escape);
  QCOMPARE(dismissed.count(), 1);
  QCOMPARE(dismissed.takeFirst().first().value<SearchListPopup::Dismissal>(),
           SearchListPopup::Dismissal::Cancelled);

  changed.clear();
  popup.setRows({row(2, QStringLiteral("Fetch feeds")),
                 row(4, QStringLiteral("Refresh metadata"))}, 4);
  popup.openAt(anchorAt(), QStringLiteral("Search"), {});
  QVERIFY(popup.query().isEmpty());
  QCOMPARE(changed.count(), 0);
  QCOMPARE(popup.selectedId().value_or(-1), 4);
  popup.hide();
  QCOMPARE(dismissed.count(), 1);
  QCOMPARE(dismissed.takeFirst().first().value<SearchListPopup::Dismissal>(), SearchListPopup::Dismissal::Outside);
}

void TestSearchListPopup::doesNotActivateDuringInputMethodComposition() {
  SearchListPopup popup;
  popup.setRows({row(8, QStringLiteral("Settings"))});
  popup.openAt(anchorAt(), QStringLiteral("Search"), {});
  auto* edit = popup.findChild<QLineEdit*>();
  QVERIFY(edit != nullptr);
  QSignalSpy activated(&popup, &SearchListPopup::activationRequested);

  QInputMethodEvent preedit(QStringLiteral("composition"), {});
  QApplication::sendEvent(edit, &preedit);
  QTest::keyClick(edit, Qt::Key_Return);
  QCOMPARE(activated.count(), 0);

  QInputMethodEvent committed;
  committed.setCommitString(QStringLiteral("query"));
  QApplication::sendEvent(edit, &committed);
  QTest::keyClick(edit, Qt::Key_Return);
  QCOMPARE(activated.count(), 1);
  QCOMPARE(activated.first().first().toInt(), 8);

  popup.setRows({row(8, QStringLiteral("Settings"), {}, false)});
  QVERIFY(!popup.selectedId());
  QTest::keyClick(edit, Qt::Key_Return);
  QCOMPARE(activated.count(), 1);
}

void TestSearchListPopup::fitsOnScreen() {
  const QRect screen = QGuiApplication::primaryScreen()->availableGeometry();
  SearchListPopup popup;
  QVector<SearchListPopup::Row> rows;
  for (int id = 0; id < 25; ++id) {
    rows.append(row(id, QStringLiteral("Command %1").arg(id)));
  }

  popup.setRows(std::move(rows));
  popup.openAt(anchorAt(screen.bottomRight()), QStringLiteral("Search"), QString(100, QLatin1Char('A')));
  QVERIFY(screen.contains(popup.geometry()));
  const QPoint editor_position = popup.findChild<QLineEdit*>()->mapToGlobal(QPoint());
  popup.setRows({row(8, QStringLiteral("Settings"))});
  QCOMPARE(popup.findChild<QLineEdit*>()->mapToGlobal(QPoint()), editor_position);
}

QTEST_MAIN(TestSearchListPopup)

#include "test_searchlistpopup.moc"
