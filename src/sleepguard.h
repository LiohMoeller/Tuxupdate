#pragma once
#include <QString>

class SleepGuard final {
    Q_DISABLE_COPY(SleepGuard)
public:
    SleepGuard() = default;
    ~SleepGuard() { end(); }
    bool begin();
    void end();
    static int run(const QString &owner);
private:
    QString lease;
};
