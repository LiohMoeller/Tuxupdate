#include "sleepguard.h"
#include <QDBusObjectPath>
#pragma once
#include <QObject>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QSettings>
#include <QTimer>
#include <functional>
class QEventLoop;
class UpdateBackend final : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString installedVersion READ installedVersion NOTIFY stateChanged)
    Q_PROPERTY(QString availableVersion READ availableVersion NOTIFY stateChanged)
    Q_PROPERTY(QString status READ status NOTIFY stateChanged)
    Q_PROPERTY(int progress READ progress NOTIFY stateChanged)
    Q_PROPERTY(bool progressIndeterminate READ progressIndeterminate NOTIFY stateChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)
    Q_PROPERTY(bool checking READ checking NOTIFY stateChanged)
    Q_PROPERTY(bool checkSucceeded READ checkSucceeded NOTIFY stateChanged)
    Q_PROPERTY(QString checkTitle READ checkTitle NOTIFY stateChanged)
    Q_PROPERTY(bool updateAvailable READ updateAvailable NOTIFY stateChanged)
    Q_PROPERTY(bool rebootRequired READ rebootRequired NOTIFY stateChanged)
    Q_PROPERTY(bool foregroundStatusVisible READ foregroundStatusVisible WRITE setForegroundStatusVisible NOTIFY foregroundStatusVisibleChanged)
    Q_PROPERTY(bool autoCheck READ autoCheck NOTIFY stateChanged)
    Q_PROPERTY(bool autoDownload READ autoDownload NOTIFY stateChanged)
    Q_PROPERTY(bool autoRetry READ autoRetry NOTIFY stateChanged)
    Q_PROPERTY(bool downloadOnMobile READ downloadOnMobile NOTIFY stateChanged)
    Q_PROPERTY(bool downloadReady READ downloadReady NOTIFY stateChanged)
    Q_PROPERTY(bool notificationsEnabled READ notificationsEnabled NOTIFY stateChanged)
    Q_PROPERTY(QString lastCheck READ lastCheck NOTIFY stateChanged)
    Q_PROPERTY(QString releaseNotes READ releaseNotes NOTIFY stateChanged)
    Q_PROPERTY(QString errorString READ errorString NOTIFY stateChanged)
    Q_PROPERTY(QString errorDetails READ errorDetails NOTIFY stateChanged)
public:
    explicit UpdateBackend(QObject *parent=nullptr);
    ~UpdateBackend() override;
    QString installedVersion() const { return m_installedVersion; }
    QString availableVersion() const { return m_availableVersion; }
    QString status() const { return m_status; }
    int progress() const { return m_progress; }
    bool progressIndeterminate() const {
        return m_busy&&(m_phase=="Install"||m_phase=="external-install");
    }
    bool busy() const { return m_busy; }
    bool checking() const { return m_checking; }
    bool checkSucceeded() const { return m_checkSucceeded; }
    QString checkTitle() const;
    bool updateAvailable() const { return !m_availableVersion.isEmpty() && m_availableVersion != m_installedVersion; }
    bool rebootRequired() const { return m_rebootRequired; }
    bool foregroundStatusVisible() const { return m_foregroundStatusVisible; }
    void setForegroundStatusVisible(bool visible);
    bool keepAliveForCompletion() const;
    bool autoCheck() const { return m_settings.value("autoCheck",true).toBool(); }
    bool notificationsEnabled() const { return m_settings.value("notificationsEnabled",true).toBool(); }
    bool autoDownload() const { return autoCheck() && m_settings.value("autoDownload",true).toBool(); }
    bool autoRetry() const { return autoDownload() && m_settings.value("autoRetry",true).toBool(); }
    bool downloadOnMobile() const { return m_settings.value("downloadOnMobile",false).toBool(); }
    bool downloadReady() const { return !m_verifiedDownloadVersion.isEmpty() && m_verifiedDownloadVersion==m_availableVersion; }
    QString lastCheck() const { return m_lastCheck; }
    QString releaseNotes() const { return m_releaseNotes; }
    QString errorString() const { return m_error; }
    QString errorDetails() const { return m_errorDetails; }
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void installUpdate();
    Q_INVOKABLE void reboot();
    Q_INVOKABLE void setAutoCheck(bool enabled);
    Q_INVOKABLE void setAutoDownload(bool enabled);
    Q_INVOKABLE void setDownloadOnMobile(bool enabled);
    Q_INVOKABLE void setAutoRetry(bool enabled);
    Q_INVOKABLE void setNotificationsEnabled(bool enabled);
    int backgroundCheck();
signals:
    void stateChanged();
    void foregroundStatusVisibleChanged();
private slots:
    void networkStateChanged(uint state);
    void finishJob(quint64 id, const QDBusObjectPath &path, int status);
    void backgroundJobRemoved(quint64 id, const QDBusObjectPath &path, int status);
private:
    friend struct MonitorTest;
    using ReplyHandler = std::function<void(const QDBusMessage&)>;
    void call(const QString&, const QString&, const QString&, const QList<QVariant>&, ReplyHandler);
    void loadInstalledVersion();
    void loadJob();
    enum class VersionState { Unknown, Available, Partial, Pending, Installed };
    static VersionState describeState(const QDBusMessage&,const QString&);
    static bool jobsIdle(const QDBusMessage&);
    void describeLocal(const QString&, std::function<void(VersionState)>);
    void checkPendingReboot(std::function<void()> done={});
    void prepareJob(const QString&);
    void recoverPartial(const QString&);
    void submitJob(const QString&);
    void startJob(const QString&);
    void pollJob();
    void setError(const QString&);
    void setCheckError(bool offline, const QString &details = {});
    void beginCheck(bool manual);
    void probeNetwork(bool active);
    void checkNew();
    bool retryCheck();
    static int checkRetryDelay(int completed);
    static int retryDelay(int completed);
    static bool retryableDownloadFailure(int status);
    void clearDownloadRetry();
    void waitForDownloadRetry(int delay);
    void finishFailedDownload(int status);
    int backgroundAttempt();
    int m_downloadRetries = 0, m_retryNetworkWaits = 0, m_failedDownloadStatus = 0;
    void sendNotification(const QString&, const QString&,std::function<void(bool)> done={});
    void announceRestart(const QString&,std::function<void()> done);
    void syncVisibleRestart();
    static QString visibleRestartService(const QString &version);
    bool restartVisibleElsewhere(const QString &version) const;
    bool batterySafe(QString *reason) const;
    void applyTimerState();
    void applyRetryTimer(bool enabled);
    bool networkAllowsAutomaticDownload() const;
    bool vacuumIncomplete(QString *error=nullptr) const;
    QEventLoop *m_backgroundLoop = nullptr;
    QString m_backgroundJobPath;
    int m_backgroundJobStatus = -1;
    QDBusConnection m_bus = QDBusConnection::systemBus();
    SleepGuard m_guard;
    QString m_phase;
    bool protect();
    bool m_submitting=false;
    void releaseSubmission();
    bool m_pollPending = false;
    int m_pollFailures = 0;
    QTimer m_poll;
    QSettings m_settings;
    QString m_installedVersion, m_availableVersion, m_status, m_jobPath, m_jobVersion, m_verifiedDownloadVersion;
    QString m_lastCheck, m_releaseNotes, m_error, m_errorDetails;
    int m_progress = 0, m_pendingRebootChecks = 0;
    bool m_foregroundStatusVisible = false;
    QString m_rebootVersion, m_visibleRestartService;
    uint m_networkState = 0;
    int m_checkRetries = 0;
    bool m_checking = false, m_checkSucceeded = false, m_checkFailed = false, m_offline = false;
    bool m_busy = false, m_rebootRequired = false, m_recoveryAttempted = false;
};

