// Copyright (C) 2026 Paul McKinney
#pragma once

#include <QObject>
#include <QTimer>

#include <functional>

class QCoreApplication;

// Tells cloud sync when the user has stepped away from the app.
//
// The monitor watches input the window system delivers to this application
// (keyboard, mouse, wheel, touch, pen) and the app becoming active. After
// idleTimeoutMs without either it reports idle; the next input or activation
// reports active again at once. A window left in front overnight therefore
// counts as idle, and so does an app left in the background, since it gets
// no input. Only spontaneous events count, so animations or code that sends
// synthetic events cannot keep it awake. Uses Qt alone, so it behaves the
// same on Windows, macOS and Linux.
class SyncIdleMonitor : public QObject
{
    Q_OBJECT

public:
    static constexpr int kDefaultIdleTimeoutMs = 10 * 60 * 1000;
    static constexpr int kDefaultCheckIntervalMs = 30 * 1000;

    using Clock = std::function<qint64()>;

    explicit SyncIdleMonitor(QObject *parent = nullptr);

    void setIdleTimeoutMs(int ms) { m_idleTimeoutMs = ms; }
    void setCheckIntervalMs(int ms);
    // Milliseconds since the epoch. The default is wall-clock time, so time the
    // computer spends asleep counts toward the timeout. Tests replace it.
    void setClock(Clock clock);

    // Installs the event filter on app and starts checking.
    void start(QCoreApplication *app);

    bool isIdle() const { return m_idle; }

    // Records user activity now; reports active if the monitor was idle.
    void noteActivity();
    // Reports idle if the timeout has passed. Runs on the check timer.
    void evaluate();

signals:
    void idleChanged(bool idle);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    Clock  m_clock;
    QTimer m_checkTimer;
    qint64 m_lastActivity = 0;
    int    m_idleTimeoutMs = kDefaultIdleTimeoutMs;
    bool   m_idle = false;
};
