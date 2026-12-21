// For license of this file, see <project-root-folder>/LICENSE.md.

#ifndef SCRIPTEXCEPTION_H
#define SCRIPTEXCEPTION_H

#include "exceptions/applicationexception.h"

#include <QCoreApplication>

class RSSGUARD_DLLSPEC ScriptException : public ApplicationException {
  Q_DECLARE_TR_FUNCTIONS(ScriptException)

  public:
    enum class Reason {
      ExecutionLineInvalid,
      InterpreterNotFound,
      InterpreterError,
      InterpreterTimeout,
      OtherError
    };

    explicit ScriptException(Reason reason = Reason::OtherError, const QString& message = QString());

    void raise() const override {
      throw *this;
    }
    ScriptException* clone() const override {
      return new ScriptException(*this);
    }

    Reason reason() const;

  private:
    QString messageForReason(Reason reason) const;

  private:
    Reason m_reason;
};

#endif // SCRIPTEXCEPTION_H
