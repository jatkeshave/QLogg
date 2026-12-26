// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include "qlogg/core/IByteSource.h"
#include "qlogg/core/Types.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace qlogg::test {

class ScopedTempDir {
public:
    explicit ScopedTempDir(std::string_view prefix = "qlogg-test-") {
        static std::atomic<std::uint64_t> counter{1};
        const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
        const std::string name = std::string(prefix) + std::to_string(::getpid()) + "-" +
                                 std::to_string(counter.fetch_add(1, std::memory_order_relaxed)) +
                                 "-" + std::to_string(now);
        path_ = std::filesystem::temp_directory_path() / name;
        std::filesystem::create_directories(path_);
    }

    ~ScopedTempDir() {
        if (!path_.empty()) {
            std::error_code ec;
            std::filesystem::remove_all(path_, ec);
        }
    }

    ScopedTempDir(const ScopedTempDir&) = delete;
    ScopedTempDir& operator=(const ScopedTempDir&) = delete;
    ScopedTempDir(ScopedTempDir&&) = delete;
    ScopedTempDir& operator=(ScopedTempDir&&) = delete;

    [[nodiscard]] const std::filesystem::path& path() const noexcept {
        return path_;
    }

    [[nodiscard]] std::filesystem::path file(std::string_view filename) const {
        return path_ / filename;
    }

private:
    std::filesystem::path path_;
};

class InMemoryByteSource final : public core::IByteSource {
public:
    explicit InMemoryByteSource(std::vector<std::byte> bytes = {}) : bytes_(std::move(bytes)) {}

    explicit InMemoryByteSource(std::string_view text) {
        bytes_.resize(text.size());
        if (!text.empty()) {
            std::memcpy(bytes_.data(), text.data(), text.size());
        }
    }

    void setBytes(std::vector<std::byte> bytes) {
        bytes_ = std::move(bytes);
    }

    [[nodiscard]] std::uint64_t size() const override {
        return bytes_.size();
    }

    core::Result<std::uint64_t> refreshSize() override {
        return static_cast<std::uint64_t>(bytes_.size());
    }

    core::Result<std::size_t> readSpan(core::ByteOffset offset, std::span<std::byte> out) override {
        if (offset >= bytes_.size() || out.empty()) {
            return std::size_t{0};
        }
        const std::size_t avail = bytes_.size() - static_cast<std::size_t>(offset);
        const std::size_t n = std::min(avail, out.size());
        std::memcpy(out.data(), bytes_.data() + offset, n);
        return n;
    }

    core::Result<std::shared_ptr<const core::ChunkBuffer>>
    readChunk(core::ByteOffset alignedOffset) override {
        auto buf = std::make_shared<core::ChunkBuffer>();
        const std::size_t aligned =
            static_cast<std::size_t>((alignedOffset / core::kChunkBytes) * core::kChunkBytes);
        if (aligned < bytes_.size()) {
            const std::size_t avail = bytes_.size() - aligned;
            const std::size_t n = std::min(avail, core::kChunkBytes);
            buf->data.resize(n);
            std::memcpy(buf->data.data(), bytes_.data() + aligned, n);
            buf->validBytes = n;
        }
        return std::shared_ptr<const core::ChunkBuffer>(std::move(buf));
    }

    core::Result<std::unique_ptr<core::ISequentialCursor>>
    openSequentialCursor(core::ByteOffset startOffset) override {
        return std::unique_ptr<core::ISequentialCursor>(
            std::make_unique<Cursor>(bytes_, startOffset));
    }

    core::Result<> reopenHostPath() override {
        return std::monostate{};
    }

    core::Result<> reopenFromDirectory(int /*dirFd*/, const char* /*basename*/) override {
        return std::monostate{};
    }

    [[nodiscard]] core::FileIdentity fileIdentity() const override {
        return core::FileIdentity{1, 1, bytes_.size(), 0};
    }

private:
    class Cursor final : public core::ISequentialCursor {
    public:
        Cursor(const std::vector<std::byte>& data, core::ByteOffset start)
            : data_(data), pos_(start) {}

        core::Result<std::size_t> readNext(std::span<std::byte> out) override {
            if (pos_ >= data_.size() || out.empty()) {
                return std::size_t{0};
            }
            const std::size_t avail = data_.size() - static_cast<std::size_t>(pos_);
            const std::size_t n = std::min(avail, out.size());
            std::memcpy(out.data(), data_.data() + pos_, n);
            pos_ += n;
            return n;
        }

        [[nodiscard]] core::ByteOffset position() const override {
            return pos_;
        }

    private:
        const std::vector<std::byte>& data_;
        core::ByteOffset pos_ = 0;
    };

    std::vector<std::byte> bytes_;
};

} // namespace qlogg::test
