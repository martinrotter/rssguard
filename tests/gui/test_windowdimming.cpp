// For license of this file, see <project-root-folder>/LICENSE.md.

#include "gui/windowdimming.h"

#include <QApplication>
#include <QDialog>
#include <QPropertyAnimation>
#include <QPushButton>
#include <QtTest>

namespace {
  void prepareWindow(QWidget& window) {
    auto palette = window.palette();
    palette.setColor(QPalette::Window, Qt::white);
    window.setPalette(palette);
    window.setAutoFillBackground(true);
    window.resize(160, 120);
  }

  bool isDimmed(QWidget& window) {
    return window.grab().toImage().pixelColor(4, 4).red() < 220;
  }
}

class TestWindowDimming : public QObject {
    Q_OBJECT

  private slots:
    void followsNestedModality();
    void followsApplicationModality();
    void appliesSettingToOpenDialogs();
    void combinesManualRequestsWithModality();
    void fadesInAndOutWithTheSameDuration();
};

void TestWindowDimming::followsNestedModality() {
  WindowDimming dimming(*qApp, {true});
  QWidget window;
  prepareWindow(window);
  window.show();
  QVERIFY(!isDimmed(window));

  QDialog dialog(&window);
  prepareWindow(dialog);
  dialog.open();
  QVERIFY(isDimmed(window));
  QVERIFY(!isDimmed(dialog));

  QDialog nested(&dialog);
  nested.open();
  QVERIFY(isDimmed(window));
  QVERIFY(isDimmed(dialog));

  nested.hide();
  QVERIFY(isDimmed(window));
  QVERIFY(!isDimmed(dialog));

  dialog.reject();
  QVERIFY(!isDimmed(window));
}

void TestWindowDimming::followsApplicationModality() {
  WindowDimming dimming(*qApp, {true});
  QWidget first;
  QWidget second;
  prepareWindow(first);
  prepareWindow(second);
  first.show();
  second.show();

  QDialog dialog(&first);
  dialog.setWindowModality(Qt::ApplicationModal);
  dialog.show();
  QVERIFY(isDimmed(first));
  QVERIFY(isDimmed(second));

  dialog.reject();
  QVERIFY(!isDimmed(first));
  QVERIFY(!isDimmed(second));
}

void TestWindowDimming::appliesSettingToOpenDialogs() {
  WindowDimming dimming(*qApp, {false});
  QWidget window;
  prepareWindow(window);
  window.show();
  QDialog dialog(&window);
  dialog.open();
  QVERIFY(!isDimmed(window));

  dimming.setOptions({true});
  QVERIFY(isDimmed(window));
  dimming.setOptions({false});
  QVERIFY(!isDimmed(window));

  dialog.reject();
  dimming.setOptions({true});
  QVERIFY(!isDimmed(window));
}

void TestWindowDimming::combinesManualRequestsWithModality() {
  WindowDimming dimming(*qApp, {true});
  QWidget window;
  prepareWindow(window);
  window.show();
  QPushButton button(&window);
  button.move(30, 30);
  button.show();

  QDialog dialog(&window);
  {
    const WindowDimming::Request first(&dimming, &button);
    {
      const WindowDimming::Request second(&dimming, &window);
      QVERIFY(isDimmed(window));
      QCOMPARE(window.childAt(button.geometry().center()), static_cast<QWidget*>(&button));
      dialog.open();
    }
    QVERIFY(isDimmed(window));
  }

  QVERIFY(isDimmed(window));
  dialog.reject();
  QVERIFY(!isDimmed(window));
}

void TestWindowDimming::fadesInAndOutWithTheSameDuration() {
  constexpr int duration = 240;
  WindowDimming dimming(*qApp, {true, Qt::red, 40, duration});
  QWidget window;
  prepareWindow(window);
  window.show();

  QDialog dialog(&window);
  dialog.open();
  auto* animation = window.findChild<QPropertyAnimation*>();
  QVERIFY(animation != nullptr);
  QCOMPARE(animation->duration(), duration);
  QCOMPARE(animation->startValue().toReal(), 0.0);
  QCOMPARE(animation->endValue().toReal(), 0.4);
  animation->setCurrentTime(duration);
  QCOMPARE(window.grab().toImage().pixelColor(4, 4), QColor(255, 153, 153));

  dialog.reject();
  QCOMPARE(animation->duration(), duration);
  QCOMPARE(animation->startValue().toReal(), 0.4);
  QCOMPARE(animation->endValue().toReal(), 0.0);
  animation->setCurrentTime(duration / 2);
  const qreal remaining_opacity = animation->currentValue().toReal();
  QVERIFY(remaining_opacity > 0 && remaining_opacity < 0.4);

  dialog.open();
  QCOMPARE(animation->startValue().toReal(), remaining_opacity);
  animation->setCurrentTime(duration);
  QCOMPARE(window.grab().toImage().pixelColor(4, 4), QColor(255, 153, 153));

  dialog.reject();
  animation->setCurrentTime(duration);
  QCOMPARE(window.grab().toImage().pixelColor(4, 4), QColor(Qt::white));
}

QTEST_MAIN(TestWindowDimming)

#include "test_windowdimming.moc"
