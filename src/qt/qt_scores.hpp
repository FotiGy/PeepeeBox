/*
 * PeepeeBox - shared high scores, the desktop's half (see 86box/hiscore.h).
 */
#ifndef QT_SCORES_HPP
#define QT_SCORES_HPP

#include <QString>

class QObject;
class QWidget;

namespace SharedScores {
/* The group's page, https://.../g/<code>; empty when nothing is shared. */
QString link();
/* Send the image's scores and fetch everybody's, to be merged in at the next
   (re)start. Waits a few seconds at most; returns what went wrong, or nothing. */
QString sync(const QString &image);
/* Both ways every few seconds from now on, without waiting for anything. The image
   is hdd[0].fn, whatever that is at the time. */
void startLive(QObject *parent);
/* Tools > Shared scores. */
void showDialog(QWidget *parent, const QString &image);
}

#endif // QT_SCORES_HPP
