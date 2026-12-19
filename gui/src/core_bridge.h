// FreeRAR GUI — thin C++ bridge over the Rust FFI (JSON in / JSON out)
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <QJsonObject>
#include <QObject>
#include <QString>

#include <functional>

#include "freerar_ffi.h"

class CoreBridge : public QObject {
    Q_OBJECT
public:
    using DoneHandler = std::function<void(int code, const QString& json, const QString& error)>;
    using AskHandler = std::function<int(const QString& path, quint64 size)>;

    explicit CoreBridge(QObject* parent = nullptr);
    ~CoreBridge() override;

    void setAskHandler(AskHandler handler);
    void start(const QJsonObject& request, DoneHandler done);
    void cancel();
    bool busy() const { return task_ != nullptr; }

signals:
    void progressChanged(quint64 done, quint64 total, int index, int count, const QString& current);

private:
    struct CallbackData {
        CoreBridge* self = nullptr;
        DoneHandler done;
    };
    static void progressTrampoline(void* user, const FrProgress* p);
    static void doneTrampoline(void* user, int code, const char* json, const char* error);
    static int askTrampoline(void* user, const char* path, uint64_t size);
    void finishTask(CallbackData* data, int code, const QString& json, const QString& error);

    FrEngine* engine_ = nullptr;
    FrTask* task_ = nullptr;
    CallbackData* current_ = nullptr;
    AskHandler ask_handler_;
};
