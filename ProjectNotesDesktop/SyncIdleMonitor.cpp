// Copyright (C) 2026 Paul McKinney
#include "SyncIdleMonitor.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QEvent>
#include <QGuiApplication>

SyncIdleMonitor::SyncIdleMonitor(QObject *parent)
    : QObject(parent)
    , m_clock([] { return QDateTime::currentMSecsSinceEpoch(); })
{
    m_lastActivity = m_clock();
    m_checkTimer.setInterval(kDefaultCheckIntervalMs);
    connect(&m_checkTimer, &QTimer::timeout, this, &SyncIdleMonitor::evaluate);
}

void SyncIdleMonitor::setCheckIntervalMs(int ms)
{
    m_checkTimer.setInterval(ms);
}

void SyncIdleMonitor::setClock(Clock clock)
{
    m_clock = std::move(clock);
    m_lastActivity = m_clock();
}

void SyncIdleMonitor::start(QCoreApplication *app)
{
    if (!app)
        return;
    app->installEventFilter(this);
    if (auto *gui = qobject_cast<QGuiApplication *>(app)) {
        connect(gui, &QGuiApplication::applicationStateChanged, this,
                [this](Qt::ApplicationState state) {
                    if (state == Qt::ApplicationActive)
                        noteActivity();
                });
    }
    noteActivity();
    m_checkTimer.start();
}

void SyncIdleMonitor::noteActivity()
{
    m_lastActivity = m_clock();
    if (m_idle) {
        m_idle = false;
        emit idleChanged(false);
    }
}

void SyncIdleMonitor::evaluate()
{
    // A clock set backwards gives a negative gap, which reads as recent activity.
    if (!m_idle && m_clock() - m_lastActivity >= m_idleTimeoutMs) {
        m_idle = true;
        emit idleChanged(true);
    }
}

bool SyncIdleMonitor::eventFilter(QObject *watched, QEvent *event)
{
    // Every event in the app passes here: keep it to a type switch.
    switch (event->type()) {
    case QEvent::KeyPress:
    case QEvent::MouseButtonPress:
    case QEvent::MouseMove:
    case QEvent::Wheel:
    case QEvent::TouchBegin:
    case QEvent::TabletPress:
        if (event->spontaneous())
            noteActivity();
        break;
    default:
        break;
    }
    return QObject::eventFilter(watched, event);
}
