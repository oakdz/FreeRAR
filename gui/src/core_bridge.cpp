// FreeRAR GUI — thin C++ bridge over the Rust FFI (implementation)
// SPDX-License-Identifier: GPL-3.0-or-later

#include "core_bridge.h"

#include <QJsonDocument>
#include <QMetaObject>
#include <QThread>

CoreBridge::CoreBridge(QObject* parent) : QObject(parent) {
    engine_ = fr_engine_new();
}

CoreBridge::~CoreBridge() {
    if (task_) {
        fr_task_cancel(task_);
        fr_task_free(task_);
        task_ = nullptr;
    }
    delete current_;
    current_ = nullptr;
    if (engine_) fr_engine_free(engine_);
}

void CoreBridge::setAskHandler(AskHandler handler) {
    ask_handler_ = std::move(handler);
}

void CoreBridge::start(const QJsonObject& request, DoneHandler done) {
    if (!engine_ || task_) return;
    auto* data = new CallbackData{this, std::move(done)};
    current_ = data;
    const QByteArray json = QJsonDocument(request).toJson(QJsonDocument::Compact);
    task_ = fr_task_start(engine_, json.constData(),
                          ask_handler_ ? &CoreBridge::askTrampoline : nullptr,
                          &CoreBridge::progressTrampoline,
                          &CoreBridge::doneTrampoline, data);
    if (!task_) {
        current_ = nullptr;
        auto handler = std::move(data->done);
        delete data;
        if (handler) handler(7, QStringLiteral("{}"), QStringLiteral("cannot start task"));
    }
}

void CoreBridge::cancel() {
    if (task_) fr_task_cancel(task_);
}

void CoreBridge::progressTrampoline(void* user, const FrProgress* p) {
    auto* data = static_cast<CallbackData*>(user);
    if (!data || !data->self || !p) return;
    QString current = p->current_utf8 ? QString::fromUtf8(p->current_utf8) : QString();
    emit data->self->progressChanged(p->bytes_done, p->bytes_total, static_cast<int>(p->entry_index),
                                     static_cast<int>(p->entry_count), current);
}

void CoreBridge::doneTrampoline(void* user, int code, const char* json, const char* error) {
    auto* data = static_cast<CallbackData*>(user);
    if (!data || !data->self) return;
    QString j = json ? QString::fromUtf8(json) : QStringLiteral("{}");
    QString e = error ? QString::fromUtf8(error) : QString();
    QMetaObject::invokeMethod(
        data->self,
        [data, code, j, e]() {
            if (data->self) data->self->finishTask(data, code, j, e);
        },
        Qt::QueuedConnection);
}

int CoreBridge::askTrampoline(void* user, const char* path, uint64_t size) {
    auto* data = static_cast<CallbackData*>(user);
    if (!data || !data->self) return 1;
    CoreBridge* self = data->self;
    QString p = path ? QString::fromUtf8(path) : QString();
    int result = 1; // skip by default
    QMetaObject::invokeMethod(
        self,
        [self, &result, p, size]() {
            if (self->ask_handler_) result = self->ask_handler_(p, size);
        },
        Qt::BlockingQueuedConnection);
    return result;
}

void CoreBridge::finishTask(CallbackData* data, int code, const QString& json, const QString& error) {
    // The worker thread has already invoked its done callback; joining is quick.
    if (task_) {
        fr_task_free(task_);
        task_ = nullptr;
    }
    if (current_ == data) current_ = nullptr;
    if (data) {
        auto handler = std::move(data->done);
        delete data;
        if (handler) handler(code, json, error);
    }
}
