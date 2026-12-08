// For license of this file, see <project-root-folder>/LICENSE.md.

#include "gui/reusable/searchlistpopup.h"

#include <utility>

#include <QApplication>
#include <QInputMethodEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListView>
#include <QMetaType>
#include <QMouseEvent>
#include <QRegion>
#include <QScreen>
#include <QSignalSpy>
#include <QTest>
#include <QTextDocument>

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
    void initTestCase();
    void activatesEnabledRowsWithKeyboardAndMouse();
    void pinGesturesKeepThePopupOpen();
    void revealsHeadingWhenReturningToFirstResult();
    void suppressesMouseReplayOnlyAtTheOpener();
    void tooltipsDisplayLiteralText();
    void resetsQueryAndPreservesPreparedRows();
    void doesNotActivateDuringInputMethodComposition();
    void fitsOnScreen();
};

void TestSearchListPopup::initTestCase() {
  // Qt 5's QSignalSpy uses the unqualified type name from the signal.
  qRegisterMetaType<SearchListPopup::Dismissal>("Dismissal");
}

void TestSearchListPopup::activatesEnabledRowsWithKeyboardAndMouse() {
  SearchListPopup popup;
  const QVector<SearchListPopup::Row> rows{row(1, QStringLiteral("Fetch feed"), QStringLiteral("Feeds")),
                                          row(2, QStringLiteral("Remove feed"), QStringLiteral("Feeds"), false),
                                          row(3, QStringLiteral("Read article"), QStringLiteral("Articles"))};
  popup.setRows(rows);
  QSignalSpy activated(&popup, &SearchListPopup::activationRequested);
  QSignalSpy dismissed(&popup, &SearchListPopup::dismissed);
  connect(&popup, &SearchListPopup::activationRequested, &popup, &SearchListPopup::closeForActivation);

  popup.openAt(anchorAt(), QStringLiteral("Search"), QStringLiteral("Selection"));
  auto* edit = popup.findChild<QLineEdit*>();
  auto* context = popup.findChild<QLabel*>();
  auto* view = popup.findChild<QListView*>();
  QVERIFY(edit != nullptr && context != nullptr && view != nullptr);
  QCOMPARE(context->text(), QStringLiteral("Selection"));
  QVERIFY(edit->geometry().bottom() < context->geometry().top());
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

void TestSearchListPopup::pinGesturesKeepThePopupOpen() {
  SearchListPopup popup;
  popup.setRows({row(1, QStringLiteral("Fetch feed")), row(2, QStringLiteral("Read article"))},
                std::nullopt,
                {{1, false}, {2, true}});
  QSignalSpy pin_requests(&popup, &SearchListPopup::pinRequested);
  QSignalSpy activations(&popup, &SearchListPopup::activationRequested);
  popup.openAt(anchorAt(), QStringLiteral("Search"), {});

  auto* edit = popup.findChild<QLineEdit*>();
  auto* view = popup.findChild<QListView*>();
  QVERIFY(edit != nullptr && view != nullptr);
  QTest::keyClick(edit, Qt::Key_Return, Qt::ShiftModifier);
  QCOMPARE(pin_requests.count(), 1);
  QCOMPARE(pin_requests.takeFirst().first().toInt(), 1);

  const auto second = view->model()->index(1, 0);
  const auto second_rect = view->visualRect(second);
  const QPoint trailing_pin(second_rect.right() - 8, second_rect.center().y());
  QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, trailing_pin);
  QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, second_rect.center());
  QCOMPARE(pin_requests.count(), 0);
  QCOMPARE(activations.count(), 0);

  QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, trailing_pin);
  QCOMPARE(pin_requests.count(), 1);
  QCOMPARE(pin_requests.takeFirst().first().toInt(), 2);
  QCOMPARE(popup.selectedId().value_or(-1), 2);
  QVERIFY(popup.isVisible());
  QCOMPARE(activations.count(), 0);

  popup.setLayoutDirection(Qt::RightToLeft);
  const auto rtl_rect = view->visualRect(second);
  QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(rtl_rect.left() + 8, rtl_rect.center().y()));
  QCOMPARE(pin_requests.count(), 1);
  QCOMPARE(pin_requests.takeFirst().first().toInt(), 2);

  QTest::keyClick(edit, Qt::Key_Return);
  QCOMPARE(activations.count(), 1);
  QCOMPARE(activations.takeFirst().first().toInt(), 2);
}

void TestSearchListPopup::revealsHeadingWhenReturningToFirstResult() {
  SearchListPopup popup;
  QVector<SearchListPopup::Row> rows;
  for (int id = 0; id < 25; ++id) {
    rows.append(row(id, QStringLiteral("Command %1").arg(id), QStringLiteral("Commands")));
  }
  popup.setRows(std::move(rows));
  popup.openAt(anchorAt(), QStringLiteral("Search"), {});
  auto* view = popup.findChild<QListView*>();
  auto* edit = popup.findChild<QLineEdit*>();
  QVERIFY(view != nullptr && edit != nullptr);

  const auto heading = view->model()->index(0, 0);
  const auto first = view->model()->index(1, 0);
  const auto second = view->model()->index(2, 0);
  QSignalSpy activation(&popup, &SearchListPopup::activationRequested);

  view->setCurrentIndex(second);
  view->scrollTo(first, QAbstractItemView::PositionAtTop);
  QVERIFY(view->visualRect(heading).bottom() < 0);
  QTest::keyClick(edit, Qt::Key_Up);
  QCOMPARE(popup.selectedId().value_or(-1), 0);
  QCOMPARE(view->visualRect(heading).top(), 0);

  view->scrollTo(first, QAbstractItemView::PositionAtTop);
  QVERIFY(view->visualRect(heading).bottom() < 0);
  auto* viewport = view->viewport();
  const QPoint first_pos = view->visualRect(first).center();
  QTest::mousePress(viewport, Qt::LeftButton, Qt::NoModifier, view->visualRect(second).center());
  QMouseEvent drag(QEvent::MouseMove, first_pos, viewport->mapToGlobal(first_pos),
                   Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
  QApplication::sendEvent(viewport, &drag);
  QTest::mouseRelease(viewport, Qt::LeftButton, Qt::NoModifier, first_pos);
  QCOMPARE(popup.selectedId().value_or(-1), 0);
  QCOMPARE(activation.count(), 0);
  QTRY_COMPARE(view->visualRect(heading).top(), 0);

  view->scrollTo(first, QAbstractItemView::PositionAtTop);
  QTest::mouseClick(viewport, Qt::LeftButton, Qt::NoModifier, view->visualRect(first).center());
  QCOMPARE(activation.count(), 1);
  QCOMPARE(activation.first().first().toInt(), 0);
}

void TestSearchListPopup::suppressesMouseReplayOnlyAtTheOpener() {
  const QPoint center = QGuiApplication::primaryScreen()->availableGeometry().center();
  const QRect anchor(center - QPoint(40, 10), QSize(80, 20));
  const QRect opener(center - QPoint(30, 7), QSize(15, 15));

  for (const QPoint& point : {anchor.center(), opener.center()}) {
    SearchListPopup popup;
    popup.setRows({row(0, QStringLiteral("Settings"))});
    popup.openAt(anchor, QStringLiteral("Search"), {}, QRegion(opener));
    QVERIFY(!popup.geometry().contains(point));
    QMouseEvent outside_press(QEvent::MouseButtonPress, popup.mapFromGlobal(point), point,
                              Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(&popup, &outside_press);
    QCOMPARE(popup.testAttribute(Qt::WA_NoMouseReplay), opener.contains(point));
  }
}

void TestSearchListPopup::tooltipsDisplayLiteralText() {
  SearchListPopup popup;
  auto entry = row(0, QStringLiteral("<b>Budget</b>"));
  entry.detail = QStringLiteral("Work & Home");
  popup.setRows({entry});
  const auto* view = popup.findChild<QListView*>();
  QVERIFY(view != nullptr);
  const auto index = view->model()->index(0, 0);
  QTextDocument tooltip;
  tooltip.setHtml(index.data(Qt::ToolTipRole).toString());
  QCOMPARE(tooltip.toPlainText(), QStringLiteral("<b>Budget</b>\nWork & Home"));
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
