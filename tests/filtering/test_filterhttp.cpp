// For license of this file, see <project-root-folder>/LICENSE.md.

#include "core/message.h"
#include "exceptions/filteringexception.h"
#include "filtering/filteringsystem.h"
#include "filtering/messagefilter.h"
#include "miscellaneous/application.h"
#include "miscellaneous/settings.h"
#include "miscellaneous/settingskeys.h"

#include <memory>

#include <QDir>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>

// Runs real filter scripts against local HTTP server to check utils.httpRequest(),
// utils.fromUrlToJson(), utils.decodeText() and utils.encodeText().
class TestFilterHttp : public QObject {
  Q_OBJECT

  private slots:
    void initTestCase();
    void returnsResponseObjectWithArrayBuffer();
    void keepsBinaryBodyIntact();
    void sendsMethodBodyAndHeaders();
    void reportsHttpErrorStatusWithoutThrowing();
    void throwsOnInvalidUrl();
    void throwsOnConnectionFailureAndTimeout();
    void fromUrlToJsonReturnsTextOrThrows();
    void decodesAndEncodesCharsets();

  private:
    QString url(const QString& path) const;
    void run(const QString& body);

    QTcpServer m_server;
};

void TestFilterHttp::initTestCase() {
  connect(&m_server, &QTcpServer::newConnection, this, [this]() {
    while (m_server.hasPendingConnections()) {
      auto* socket = m_server.nextPendingConnection();
      connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
      connect(socket, &QTcpSocket::readyRead, this, [socket, request = QByteArray()]() mutable {
        request += socket->readAll();
        const auto headers_end = request.indexOf("\r\n\r\n");

        if (headers_end < 0) {
          return;
        }

        const auto lines = request.left(headers_end).split('\n');
        const auto request_line = lines.first().split(' ');
        QMap<QByteArray, QByteArray> headers;

        for (const auto& line : lines) {
          const auto separator = line.indexOf(':');

          if (separator > 0) {
            headers.insert(line.left(separator).toLower(), line.mid(separator + 1).trimmed());
          }
        }

        const auto body_start = headers_end + 4;
        const auto content_length = headers.value("content-length").toInt();

        if (request.size() - body_start < content_length) {
          return;
        }

        const QByteArray method = request_line.value(0);
        const QByteArray path = request_line.value(1);
        const QByteArray request_body = request.mid(body_start, content_length);
        QByteArray status = "200 OK";
        QByteArray content_type = "application/json; charset=utf-8";
        QByteArray body;

        if (path == "/slow") {
          // Never answer.
          return;
        }
        else if (path == "/json") {
          body = QStringLiteral(u"{\"score\": 0.5, \"name\": \"\u010Dau\"}").toUtf8();
        }
        else if (path == "/latin1") {
          content_type = "text/plain; charset=ISO-8859-1";
          body = QByteArray("caf\xE9", 4);
        }
        else if (path == "/binary") {
          content_type = "application/octet-stream";
          body = QByteArray("\x00\xFF\x80\x7F", 4);
        }
        else if (path == "/echo") {
          content_type = "text/plain";
          body = method + "|" + headers.value("x-test") + "|" + request_body;
        }
        else if (path == "/missing") {
          status = "404 Not Found";
          body = "{\"error\": \"missing\"}";
        }
        else if (path == "/notjson") {
          content_type = "text/plain";
          body = "not json";
        }

        socket->write("HTTP/1.1 " + status + "\r\nContent-Type: " + content_type +
                      "\r\nX-Reply: yes\r\nConnection: close\r\nContent-Length: " + QByteArray::number(body.size()) +
                      "\r\n\r\n" + body);
        socket->disconnectFromHost();
      });
    }
  });

  QVERIFY(m_server.listen(QHostAddress::LocalHost));
}

QString TestFilterHttp::url(const QString& path) const {
  return QSL("http://127.0.0.1:%1%2").arg(m_server.serverPort()).arg(path);
}

void TestFilterHttp::run(const QString& body) {
  FilteringSystem filtering(FilteringSystem::FiteringUseCase::NewArticles,
                            nullptr,
                            nullptr,
                            qApp->applicationPaths(),
                            nullptr,
                            nullptr,
                            qApp->localization(),
                            nullptr);
  Message message;

  message.m_title = QSL("HTTP test");
  filtering.setMessage(&message);
  filtering.engine().globalObject().setProperty(QSL("BASE"), url(QString()));

  MessageFilter filter;

  filter.setName(QSL("HTTP filter test"));
  filter.setScript(QSL("function check(c, m) { if (!c) throw new Error(m); }\n"
                       "function filterMessage() {\n%1\n; return Msg.Accept; }")
                   .arg(body));

  try {
    QCOMPARE(filtering.filterMessage(filter), FilterMessage::FilteringAction::Accept);
  }
  catch (const FilteringException& ex) {
    QFAIL(qPrintable(ex.message()));
  }
}

void TestFilterHttp::returnsResponseObjectWithArrayBuffer() {
  run(QSL("const r = utils.httpRequest(BASE + '/json');"
          "check(r.status === 200, 'status ' + r.status);"
          "check(r.contentType.indexOf('application/json') === 0, 'content type ' + r.contentType);"
          "check(r.headers['x-reply'] === 'yes', 'headers ' + JSON.stringify(r.headers));"
          "check(r.url === BASE + '/json', 'url ' + r.url);"
          "check(r.data instanceof ArrayBuffer, 'data is ' + Object.prototype.toString.call(r.data));"
          "check(r.text === undefined, 'unexpected text property');"
          "const j = JSON.parse(utils.decodeText(r.data, r.contentType));"
          "check(j.score === 0.5 && j.name === '\\u010Dau', 'json ' + JSON.stringify(j));"));
}

void TestFilterHttp::keepsBinaryBodyIntact() {
  run(QSL("const r = utils.httpRequest(BASE + '/binary');"
          "const b = new Uint8Array(r.data);"
          "check(b.length === 4 && b[0] === 0 && b[1] === 255 && b[2] === 128 && b[3] === 127,"
          "      'bytes ' + Array.from(b).join(','));"));
}

void TestFilterHttp::sendsMethodBodyAndHeaders() {
  run(QSL("let r = utils.httpRequest(BASE + '/echo', 'post', '\\u010Dau', { 'X-Test': 'hdr' });"
          "let t = utils.decodeText(r.data);"
          "check(t === 'POST|hdr|\\u010Dau', 'post ' + t);"

          // Binary request body is sent unchanged.
          "const bytes = new Uint8Array([0, 255, 65]).buffer;"
          "r = utils.httpRequest(BASE + '/echo', 'PUT', bytes);"
          "const b = new Uint8Array(r.data);"
          "check(b.length === 8 && b[5] === 0 && b[6] === 255 && b[7] === 65, 'put ' + Array.from(b).join(','));"

          // Custom verb goes through CustomOperation.
          "r = utils.httpRequest(BASE + '/echo', 'PATCH', 'x');"
          "t = utils.decodeText(r.data);"
          "check(t === 'PATCH||x', 'patch ' + t);"

          "let failed = false;"
          "try { utils.httpRequest(BASE + '/echo', 'POST', { a: 1 }); } catch (e) { failed = e instanceof TypeError; }"
          "check(failed, 'object body must throw TypeError');"));
}

void TestFilterHttp::reportsHttpErrorStatusWithoutThrowing() {
  run(QSL("const r = utils.httpRequest(BASE + '/missing');"
          "check(r.status === 404, 'status ' + r.status);"
          "check(JSON.parse(utils.decodeText(r.data)).error === 'missing', 'error body lost');"));
}

void TestFilterHttp::throwsOnInvalidUrl() {
  run(QSL("for (const u of ['', 'not a url', 'ftp://example.com/x', 'file:///etc/passwd']) {"
          "  let err = null;"
          "  try { utils.httpRequest(u); } catch (e) { err = e; }"
          "  check(err instanceof URIError, 'expected URIError for ' + u + ', got ' + err);"
          "}"));
}

void TestFilterHttp::throwsOnConnectionFailureAndTimeout() {
  QTcpServer closed;

  QVERIFY(closed.listen(QHostAddress::LocalHost));
  const auto closed_port = closed.serverPort();

  closed.close();

  run(QSL("let err = null;"
          "try { utils.httpRequest('http://127.0.0.1:%1/'); } catch (e) { err = e; }"
          "check(err instanceof Error && err.message.indexOf('failed') >= 0, 'refused: ' + err);"
          "err = null;"
          "const start = Date.now();"
          "try { utils.httpRequest(BASE + '/slow', 'GET', undefined, {}, 300); } catch (e) { err = e; }"
          "check(err instanceof Error, 'timeout did not throw');"
          "check(Date.now() - start < 5000, 'timeout took ' + (Date.now() - start) + ' ms');")
      .arg(closed_port));
}

void TestFilterHttp::fromUrlToJsonReturnsTextOrThrows() {
  run(QSL("const j = JSON.parse(utils.fromUrlToJson(BASE + '/json'));"
          "check(j.name === '\\u010Dau', 'json ' + JSON.stringify(j));"
          "for (const p of ['/missing', '/notjson']) {"
          "  let err = null;"
          "  try { utils.fromUrlToJson(BASE + p); } catch (e) { err = e; }"
          "  check(err instanceof Error, 'expected error for ' + p);"
          "}"
          "let err = null;"
          "try { utils.fromUrlToJson(BASE + '/notjson'); } catch (e) { err = e; }"
          "check(err instanceof SyntaxError, 'invalid JSON must be SyntaxError, got ' + err);"));
}

void TestFilterHttp::decodesAndEncodesCharsets() {
  run(QSL("const r = utils.httpRequest(BASE + '/latin1');"
          "let t = utils.decodeText(r.data, r.contentType);"
          "check(t === 'caf\\u00E9', 'content-type charset: ' + t);"
          "t = utils.decodeText(r.data, 'ISO-8859-1');"
          "check(t === 'caf\\u00E9', 'charset name: ' + t);"

          "const enc = new Uint8Array(utils.encodeText('caf\\u00E9', 'ISO-8859-1'));"
          "check(enc.length === 4 && enc[3] === 0xE9, 'latin1 encode ' + Array.from(enc).join(','));"

          "const utf = new Uint8Array(utils.encodeText('caf\\u00E9'));"
          "check(utf.length === 5 && utf[3] === 0xC3 && utf[4] === 0xA9, 'utf8 encode ' + Array.from(utf).join(','));"

          // Unknown charset falls back to UTF-8.
          "t = utils.decodeText(utils.encodeText('\\u010Dau'), 'no-such-charset');"
          "check(t === '\\u010Dau', 'fallback ' + t);"

          // Bytes from readFile() can be decoded too.
          "check(utils.decodeText(utils.encodeText('x;y')) === 'x;y', 'roundtrip');"));
}

int main(int argc, char* argv[]) {
  QCoreApplication::setAttribute(Qt::AA_ShareOpenGLContexts);
  QTemporaryDir directory;

  if (!directory.isValid()) {
    return 1;
  }

  const QString config = directory.path() + QDir::separator() + QSL(APP_CFG_PATH);
  QDir().mkpath(config);
  QSettings settings(config + QDir::separator() + QSL(APP_CFG_FILE), QSettings::IniFormat);
  settings.setValue(GROUP(General) + QSL("/") + General::ShowSplashScreen, false);
  settings.setValue(GROUP(General) + QSL("/") + General::UpdateOnStartup, false);
  settings.setValue(GROUP(GUI) + QSL("/") + GUI::UseToastNotifications, false);
  settings.sync();
  const QStringList arguments{QString::fromLocal8Bit(argv[0]),
                              QSL("--data"),
                              directory.path(),
                              QSL("--no-single-instance"),
                              QSL("--force-text-browser")};
  Application application(QSL("rssguard-filterhttp-test"), argc, argv, arguments);
  application.setQuitOnLastWindowClosed(false);
  TestFilterHttp tests;
  const int result = QTest::qExec(&tests, argc, argv);
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  QTest::qWait(100);
  QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
  return result;
}

#include "test_filterhttp.moc"
