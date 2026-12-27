/*
 * PeepeeBox - shared high scores, the desktop's half.
 *
 *          A group's page (https://.../g/<code>, scores-server/) is both the
 *          leaderboard and what this talks to. Before the machine starts the
 *          image's scores go there and everybody's come back; while it runs the
 *          two are exchanged every few seconds (pc_run() merges them in), and
 *          closing the program sends the last ones.
 *          Without a link nothing is ever sent.
 */
#include <QByteArray>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QEventLoop>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPushButton>
#include <QRegularExpression>
#include <QSettings>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>

#include "qt_scores.hpp"

extern "C" {
#include <86box/86box.h>
#include <86box/hdd.h>
#include <86box/plat.h>
#include <86box/hiscore.h>
}

namespace {
QString
cleanLink(const QString &s)
{
    static const QRegularExpression re("^https://[A-Za-z0-9.-]+/g/[A-Z2-9]{16}");
    return re.match(s.trimmed()).captured(0);
}
}

QString
SharedScores::link()
{
    const QSettings s(QSettings::IniFormat, QSettings::UserScope, "PeepeeBox", "SharedScores");
    if (s.contains("link"))
        return cleanLink(s.value("link").toString()); /* empty: sharing was turned off */
    /* Not set here yet: the one that came with this copy, if any. */
    for (const QString &dir : { QString::fromUtf8(exe_path), QCoreApplication::applicationDirPath() }) {
        QFile f(QDir(dir).filePath("scores-link.txt"));
        if (f.open(QIODevice::ReadOnly))
            return cleanLink(QString::fromUtf8(f.read(1024)));
    }
    return {};
}

namespace {
QNetworkReply *
post(QNetworkAccessManager &net, const QString &link, const QString &image)
{
    QByteArray scores(HISCORE_TEXT_MAX, '\0');
    if (hiscore_export(image.toUtf8().constData(), scores.data(), (size_t) scores.size()) < 0)
        scores[0] = '\0';
    scores.truncate((int) qstrnlen(scores.constData(), (uint) scores.size()));
    QNetworkRequest req(QUrl(link + "/sync"));
    req.setHeader(QNetworkRequest::ContentTypeHeader, "text/plain");
    return net.post(req, scores);
}

/* Hand the answer to the cabinet. Returns the HTTP status, 200 only if it was good. */
int
take(QNetworkReply *reply)
{
    const int code = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (!reply->isFinished() || (reply->error() != QNetworkReply::NoError) || (code != 200))
        return (code == 200) ? 0 : code;
    const QByteArray text = reply->read(HISCORE_TEXT_MAX);
    if (text.size() >= HISCORE_TEXT_MAX)
        return 0;
    QSettings s(QSettings::IniFormat, QSettings::UserScope, "PeepeeBox", "SharedScores");
    if (s.value("last").toString() != QString::fromLatin1(text))
        s.setValue("last", QString::fromLatin1(text));
    hiscore_set_pending(text.constData());
    return 200;
}
}

QString
SharedScores::sync(const QString &image)
{
    const QString l = link();
    if (l.isEmpty() || image.isEmpty())
        return {};

    QNetworkAccessManager net;
    QNetworkReply        *reply = post(net, l, image);
    QEventLoop            wait;
    QTimer                limit;
    limit.setSingleShot(true);
    QObject::connect(&limit, &QTimer::timeout, &wait, &QEventLoop::quit);
    QObject::connect(reply, &QNetworkReply::finished, &wait, &QEventLoop::quit);
    limit.start(6000);
    if (!reply->isFinished())
        wait.exec(QEventLoop::ExcludeUserInputEvents);

    const int code = take(reply);
    reply->abort();
    delete reply;
    if (code == 200)
        return {};

    /* Offline: the scores of the last time that worked. */
    const QSettings s(QSettings::IniFormat, QSettings::UserScope, "PeepeeBox", "SharedScores");
    hiscore_set_pending(s.value("last").toString().toLatin1().constData());
    return (code == 404) ? QObject::tr("That group no longer exists.") : QObject::tr("The score server could not be reached.");
}

void
SharedScores::startLive(QObject *parent)
{
    auto *net   = new QNetworkAccessManager(parent);
    auto *every = new QTimer(parent);
    QObject::connect(every, &QTimer::timeout, net, [net]() {
        const QString l     = link();
        const QString image = QString::fromUtf8(hdd[0].fn);
        if (l.isEmpty() || image.isEmpty() || dopause || !net->findChildren<QNetworkReply *>().isEmpty())
            return;
        QNetworkReply *reply = post(*net, l, image);
        QObject::connect(reply, &QNetworkReply::finished, net, [reply, l]() {
            if (l == link())
                take(reply);
            reply->deleteLater();
        });
        QTimer::singleShot(10000, reply, &QNetworkReply::abort);
    });
    every->start(15000);
}

void
SharedScores::showDialog(QWidget *parent, const QString &image)
{
    QDialog dlg(parent);
    dlg.setWindowTitle(QObject::tr("Shared scores"));
    auto *box  = new QVBoxLayout(&dlg);
    auto *note = new QLabel(QObject::tr("Paste the link of your group's score page. Your scores and the names "
                                        "typed with them are sent there each time you play."),
                            &dlg);
    note->setWordWrap(true);
    auto *field = new QLineEdit(link(), &dlg);
    field->setPlaceholderText("https://.../g/...");
    field->setMinimumWidth(460);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &dlg);
    auto *open    = buttons->addButton(QObject::tr("Open the leaderboard"), QDialogButtonBox::ActionRole);
    box->addWidget(note);
    box->addWidget(field);
    box->addWidget(buttons);
    open->setEnabled(!cleanLink(field->text()).isEmpty());
    QObject::connect(field, &QLineEdit::textChanged, open, [open](const QString &t) { open->setEnabled(!cleanLink(t).isEmpty()); });
    QObject::connect(open, &QPushButton::clicked, &dlg, [field]() { QDesktopServices::openUrl(QUrl(cleanLink(field->text()))); });
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dlg, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    if (dlg.exec() != QDialog::Accepted)
        return;

    const QString typed = field->text().trimmed();
    const QString l     = cleanLink(typed);
    if (l.isEmpty() && !typed.isEmpty()) {
        QMessageBox::warning(parent, QObject::tr("Shared scores"),
                             QObject::tr("That is not a score page link. It looks like https://.../g/ and 16 letters and digits."));
        return;
    }
    {
        QSettings s(QSettings::IniFormat, QSettings::UserScope, "PeepeeBox", "SharedScores");
        if (l != s.value("link").toString())
            s.remove("last");
        s.setValue("link", l);
    }
    hiscore_set_pending(nullptr);
    if (l.isEmpty())
        return;
    const QString problem = sync(image);
    QMessageBox::information(parent, QObject::tr("Shared scores"),
                             problem.isEmpty() ? QObject::tr("Connected. Your scores are shared from now on.")
                                               : problem);
}
