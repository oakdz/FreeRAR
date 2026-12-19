// FreeRAR GUI — background archive worker (implementation)
// SPDX-License-Identifier: GPL-3.0-or-later

#include "worker.h"

#include <chrono>

Worker::Worker(Kind k, QObject* parent) : QThread(parent), kind(k) {}

void Worker::run() {
    using clock = std::chrono::steady_clock;
    auto last_emit = clock::now() - std::chrono::seconds(1);
    const std::string archive = archivePath.toStdString();

    auto progress_fn = [&](const freerar::Progress& p) -> bool {
        if (cancel_requested_.load()) return false;
        auto now = clock::now();
        if (now - last_emit < std::chrono::milliseconds(50) &&
            p.entry_index != p.entry_count) {
            return true;
        }
        last_emit = now;
        emit progress(static_cast<quint64>(p.bytes_done), static_cast<quint64>(p.bytes_total),
                      p.entry_index, p.entry_count, QString::fromUtf8(p.current.c_str()));
        return !cancel_requested_.load();
    };

    switch (kind) {
        case Kind::List: {
            listResult = freerar::list(archive, progress_fn);
            bool ok = listResult.ok;
            bool cancelled = ok == false && listResult.error == "Cancelled";
            emit done(ok, cancelled, QString::fromStdString(listResult.error));
            break;
        }
        case Kind::Extract: {
            freerar::OverwriteFn ask;
            if (askFn) {
                ask = [this](const std::string& path, uint64_t size) -> freerar::OverwritePolicy {
                    return askFn(QString::fromUtf8(path.c_str()), static_cast<quint64>(size));
                };
            }
            result = freerar::extract(archive, extractOptions, progress_fn, ask);
            emit done(result.ok, result.cancelled, QString::fromStdString(result.error));
            break;
        }
        case Kind::Create: {
            std::vector<std::string> in;
            in.reserve(static_cast<size_t>(inputs.size()));
            for (const QString& s : inputs) in.push_back(s.toStdString());
            result = freerar::create(archive, in, createOptions, progress_fn);
            emit done(result.ok, result.cancelled, QString::fromStdString(result.error));
            break;
        }
        case Kind::Test: {
            result = freerar::test(archive, progress_fn);
            emit done(result.ok, result.cancelled, QString::fromStdString(result.error));
            break;
        }
    }
}
