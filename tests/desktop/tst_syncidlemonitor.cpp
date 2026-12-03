// Copyright (C) 2026 Paul McKinney
#include <QtTest>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QSignalSpy>
#include <QWindow>

#include "SyncIdleMonitor.h"

class tst_SyncIdleMonitor : public QObject
{
    Q_OBJECT

    qint64 m_now = 1'000'000;

    void useFakeClock(SyncIdleMonitor &monitor, int timeoutMs)
    {
        monitor.setClock([this] { return m_now; });
        monitor.setIdleTimeoutMs(timeoutMs);
    }

private slots:
    void init() { m_now = 1'000'000; }

    void idleOnlyAfterTimeout()
    {
        SyncIdleMonitor monitor;
        useFakeClock(monitor, 600000);
        QSignalSpy spy(&monitor, &SyncIdleMonitor::idleChanged);

        m_now += 599999;
        monitor.evaluate();
        QVERIFY(!monitor.isIdle());
        QCOMPARE(spy.count(), 0);

        m_now += 1;
        monitor.evaluate();
        QVERIFY(monitor.isIdle());
        QCOMPARE(spy.count(), 1);
        QCOMPARE(spy.at(0).at(0).toBool(), true);

        monitor.evaluate();        // stays idle without repeating the signal
        QCOMPARE(spy.count(), 1);
    }

    void activityResumesAndRestartsTimeout()
    {
        SyncIdleMonitor monitor;
        useFakeClock(monitor, 1000);
        QSignalSpy spy(&monitor, &SyncIdleMonitor::idleChanged);

        m_now += 1000;
        monitor.evaluate();
        QVERIFY(monitor.isIdle());

        monitor.noteActivity();
        QVERIFY(!monitor.isIdle());
        QCOMPARE(spy.count(), 2);
        QCOMPARE(spy.at(1).at(0).toBool(), false);

        m_now += 999;
        monitor.evaluate();
        QVERIFY(!monitor.isIdle());
    }

    void clockSetBackwardsIsNotIdle()
    {
        SyncIdleMonitor monitor;
        useFakeClock(monitor, 1000);
        m_now -= 50000;
        monitor.evaluate();
        QVERIFY(!monitor.isIdle());
    }

    void checkTimerReportsIdle()
    {
        SyncIdleMonitor monitor;
        useFakeClock(monitor, 1000);
        monitor.setCheckIntervalMs(10);
        monitor.start(qApp);
        m_now += 1000;
        QTRY_VERIFY(monitor.isIdle());
    }

    void realInputCountsSyntheticDoesNot()
    {
        QWindow window;
        window.resize(100, 100);
        window.show();
        QVERIFY(QTest::qWaitForWindowExposed(&window));

        SyncIdleMonitor monitor;
        useFakeClock(monitor, 1000);
        monitor.start(qApp);

        // Synthetic events, like those QML or plugins could send, are ignored.
        m_now += 1000;
        monitor.evaluate();
        QVERIFY(monitor.isIdle());
        QKeyEvent synthetic(QEvent::KeyPress, Qt::Key_A, Qt::NoModifier);
        QCoreApplication::sendEvent(&window, &synthetic);
        QVERIFY(monitor.isIdle());

        // Window-system input is spontaneous and resumes.
        QTest::keyClick(&window, Qt::Key_A);
        QVERIFY(!monitor.isIdle());

        m_now += 1000;
        monitor.evaluate();
        QVERIFY(monitor.isIdle());
        QTest::mouseMove(&window, QPoint(20, 30));
        QVERIFY(!monitor.isIdle());

        m_now += 1000;
        monitor.evaluate();
        QVERIFY(monitor.isIdle());
        QTest::mouseClick(&window, Qt::LeftButton, Qt::NoModifier, QPoint(40, 40));
        QVERIFY(!monitor.isIdle());
    }
};

QTEST_MAIN(tst_SyncIdleMonitor)
#include "tst_syncidlemonitor.moc"
