// For license of this file, see <project-root-folder>/LICENSE.md.

#include "gui/dialogs/formprogressworker.h"

#include "miscellaneous/application.h"
#include "miscellaneous/iconfactory.h"

#include "ui_formprogressworker.h"

#include <QKeyEvent>
#include <QPushButton>
#include <QSharedPointer>

FormProgressWorker::FormProgressWorker(QWidget* parent)
  : QDialog(parent), m_ui(new Ui::FormProgressWorker()) {
  m_ui->setupUi(this);

  setWindowFlags(Qt::WindowType::Dialog | Qt::WindowType::WindowTitleHint | Qt::WindowType::CustomizeWindowHint);

  m_btnCancel = m_ui->m_btnBox->addButton(tr("&Cancel"), QDialogButtonBox::ButtonRole::NoRole);
  m_btnCancel->setIcon(qApp->icons()->fromTheme(QSL("dialog-cancel")));

  connect(m_btnCancel, &QPushButton::clicked, this, &FormProgressWorker::requestCancellation);
}

FormProgressWorker::~FormProgressWorker() {
  delete m_ui;
}

void FormProgressWorker::requestCancellation() {
  m_wasCanceled = true;
  m_btnCancel->setEnabled(false);
  m_ui->m_lbl->setText(tr("Canceling… Waiting for active tasks to finish."));
  emit cancelRequested();
}

void FormProgressWorker::changeProgressRange(int from, int to) {
  if (from == m_ui->m_progress->minimum() && to == m_ui->m_progress->maximum()) {
    return;
  }

  if (to <= 0 || from < 0) {
    m_ui->m_progress->setRange(0, 0);
  }
  else {
    m_ui->m_progress->setRange(from, to);
  }
}

void FormProgressWorker::setProgress(int progress) {
  m_ui->m_progress->setValue(progress);
}

void FormProgressWorker::setLabel(const QString& label) {
  if (!m_wasCanceled) {
    m_ui->m_lbl->setText(label);
  }
}

void FormProgressWorker::onFinished() {
  done(m_wasCanceled ? QDialog::DialogCode::Rejected : QDialog::DialogCode::Accepted);
}

void FormProgressWorker::setCancelEnabled(bool visible) {
  m_btnCancel->setEnabled(visible);
}

void FormProgressWorker::keyPressEvent(QKeyEvent* event) {
  if (event->key() != Qt::Key::Key_Escape) {
    QDialog::keyPressEvent(event);
  }
}

int FormProgressWorker::doSingleWork(const QString& title,
                                     const std::function<void(QFutureWatcher<void>&)>& work_functor,
                                     const std::function<QString(int)>& label_functor) {
  return doSingleWork(title, false, work_functor, label_functor);
}

int FormProgressWorker::doSingleWork(const QString& title,
                                     bool can_cancel,
                                     const std::function<void(QFutureWatcher<void>&)>& work_functor,
                                     const std::function<QString(int)>& label_functor) {
  m_wasCanceled = false;
  setCancelEnabled(can_cancel);
  setWindowTitle(title);

  auto wat_fut = QSharedPointer<QFutureWatcher<void> >::create();
  m_future = QtConcurrent::run([work_functor, wat_fut]() {
    work_functor(*wat_fut);
  });

  setupFuture(m_future, *wat_fut, label_functor);

  const int result = exec();

  // QtConcurrent::run is not generally cancelable. If the dialog exits after a
  // cancellation request, keep the watcher alive until the worker functor really
  // stops using the reference it received.
  m_future.waitForFinished();

  return result;
}

void FormProgressWorker::setupFuture(QFuture<void>& future,
                                     QFutureWatcher<void>& watcher,
                                     const std::function<QString(int)>& label_functor) {
  connect(&watcher, &QFutureWatcher<void>::progressRangeChanged, this, &FormProgressWorker::changeProgressRange);
  connect(&watcher, &QFutureWatcher<void>::progressValueChanged, this, &FormProgressWorker::setProgress);
  connect(&watcher, &QFutureWatcher<void>::progressValueChanged, this, [this, label_functor](int progress) {
    setLabel(label_functor(progress));
  });
  connect(&watcher, &QFutureWatcher<void>::finished, this, &FormProgressWorker::onFinished);
  connect(this, &FormProgressWorker::cancelRequested, &watcher, &QFutureWatcher<void>::cancel);

  watcher.setFuture(future);
}

void FormProgressWorker::closeEvent(QCloseEvent* event) {
  if (m_future.isRunning()) {
    event->ignore();
  }
  else {
    event->accept();
  }
}
