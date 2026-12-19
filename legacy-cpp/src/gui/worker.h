// FreeRAR GUI — background archive worker
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QThread>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>

#include "../core/freerar.h"

class Worker : public QThread {
    Q_OBJECT
public:
    enum class Kind { List, Extract, Create, Test };

    explicit Worker(Kind kind, QObject* parent = nullptr);

    Kind kind;
    QString archivePath;
    QStringList inputs;
    freerar::CreateOptions createOptions;
    freerar::ExtractOptions extractOptions;
    bool selectedOnly = false;

    // Invoked from the worker thread when the overwrite policy is Ask.
    std::function<freerar::OverwritePolicy(const QString&, quint64)> askFn;

    // Results (valid after the thread has finished).
    freerar::Result result;
    freerar::ListResult listResult;

    void cancel() { cancel_requested_.store(true); }

signals:
    void progress(quint64 done, quint64 total, int index, int count, const QString& current);
    void done(bool ok, bool cancelled, const QString& message);

protected:
    void run() override;

private:
    std::atomic<bool> cancel_requested_{false};
};
