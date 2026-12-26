// SPDX-FileCopyrightText: 2026 Keshav Jat
// SPDX-License-Identifier: Apache-2.0

#include "SyntheticLogGenerator.h"
#include "TestFixtures.h"

#include "qlogg/core/ArchiveExtractor.h"
#include "qlogg/core/HighlighterEngine.h"
#include "qlogg/core/Pcre2SearchBackend.h"
#include "qlogg/core/ScratchpadDecoders.h"
#include "qlogg/core/Sha256.h"
#include "qlogg/core/StagingDir.h"

#include <QtTest>
#include <archive.h>
#include <archive_entry.h>
#include <zlib.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <fcntl.h>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stop_token>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

using namespace qlogg::core;
using qlogg::test::ScopedTempDir;
using qlogg::test::SyntheticLogGenerator;

namespace {

struct ZipSpec {
    std::string name;
    std::string data;
    bool isDir = false;
    bool isSymlink = false;
    bool deflate = true;
    bool encrypted = false;
};

void appendU16(std::vector<std::uint8_t>& out, std::uint16_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
}

void appendU32(std::vector<std::uint8_t>& out, std::uint32_t v) {
    out.push_back(static_cast<std::uint8_t>(v & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((v >> 8U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((v >> 16U) & 0xFFU));
    out.push_back(static_cast<std::uint8_t>((v >> 24U) & 0xFFU));
}

std::string compressZlibStream(std::string_view input, int windowBits) {
    z_stream strm{};
    if (deflateInit2(&strm, Z_BEST_COMPRESSION, Z_DEFLATED, windowBits, 8, Z_DEFAULT_STRATEGY) !=
        Z_OK) {
        return {};
    }
    strm.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(input.data()));
    strm.avail_in = static_cast<uInt>(input.size());
    std::string out;
    std::vector<char> chunk(65536U);
    int rc = Z_OK;
    while (rc != Z_STREAM_END) {
        strm.next_out = reinterpret_cast<Bytef*>(chunk.data());
        strm.avail_out = static_cast<uInt>(chunk.size());
        rc = deflate(&strm, Z_FINISH);
        out.append(chunk.data(), chunk.size() - strm.avail_out);
        if (rc != Z_OK && rc != Z_STREAM_END) {
            break;
        }
    }
    deflateEnd(&strm);
    return out;
}

bool writeZipFile(const std::filesystem::path& path, const std::vector<ZipSpec>& members) {
    std::vector<std::uint8_t> out;
    struct CentralRecord {
        std::uint32_t localOffset = 0;
        std::uint32_t crc = 0;
        std::uint32_t compSize = 0;
        std::uint32_t uncompSize = 0;
        std::uint16_t method = 0;
        std::uint16_t flags = 0;
        std::uint32_t extAttr = 0;
        std::string name;
    };
    std::vector<CentralRecord> records;
    records.reserve(members.size());

    for (const ZipSpec& member : members) {
        const auto localOffset = static_cast<std::uint32_t>(out.size());
        std::string payload = member.data;
        std::uint16_t method = 0U;
        if (member.deflate && !member.isDir && !member.data.empty()) {
            payload = compressZlibStream(member.data, -15);
            method = 8U;
        }
        const auto crc = static_cast<std::uint32_t>(
            crc32(0UL, reinterpret_cast<const Bytef*>(member.data.data()),
                  static_cast<uInt>(member.data.size())));
        const std::uint16_t flags = member.encrypted ? 0x0001U : 0x0000U;

        appendU32(out, 0x04034B50U);
        appendU16(out, 20U);
        appendU16(out, flags);
        appendU16(out, method);
        appendU16(out, 0U);
        appendU16(out, 0U);
        appendU32(out, crc);
        appendU32(out, static_cast<std::uint32_t>(payload.size()));
        appendU32(out, static_cast<std::uint32_t>(member.data.size()));
        appendU16(out, static_cast<std::uint16_t>(member.name.size()));
        appendU16(out, 0U);
        out.insert(out.end(), member.name.begin(), member.name.end());
        out.insert(out.end(), payload.begin(), payload.end());

        std::uint32_t mode = 0100644U << 16U;
        if (member.isDir) {
            mode = 0040755U << 16U;
        } else if (member.isSymlink) {
            mode = 0120777U << 16U;
        }
        records.push_back(CentralRecord{
            localOffset,
            crc,
            static_cast<std::uint32_t>(payload.size()),
            static_cast<std::uint32_t>(member.data.size()),
            method,
            flags,
            mode,
            member.name,
        });
    }

    const auto cdOffset = static_cast<std::uint32_t>(out.size());
    for (const CentralRecord& rec : records) {
        appendU32(out, 0x02014B50U);
        appendU16(out, (3U << 8U) | 20U);
        appendU16(out, 20U);
        appendU16(out, rec.flags);
        appendU16(out, rec.method);
        appendU16(out, 0U);
        appendU16(out, 0U);
        appendU32(out, rec.crc);
        appendU32(out, rec.compSize);
        appendU32(out, rec.uncompSize);
        appendU16(out, static_cast<std::uint16_t>(rec.name.size()));
        appendU16(out, 0U);
        appendU16(out, 0U);
        appendU16(out, 0U);
        appendU16(out, 0U);
        appendU32(out, rec.extAttr);
        appendU32(out, rec.localOffset);
        out.insert(out.end(), rec.name.begin(), rec.name.end());
    }
    const auto cdSize = static_cast<std::uint32_t>(out.size()) - cdOffset;

    appendU32(out, 0x06054B50U);
    appendU16(out, 0U);
    appendU16(out, 0U);
    appendU16(out, static_cast<std::uint16_t>(records.size()));
    appendU16(out, static_cast<std::uint16_t>(records.size()));
    appendU32(out, cdSize);
    appendU32(out, cdOffset);
    appendU16(out, 0U);

    std::ofstream ofs(path, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        return false;
    }
    ofs.write(reinterpret_cast<const char*>(out.data()), static_cast<std::streamsize>(out.size()));
    return ofs.good();
}

struct TarEntrySpec {
    std::string name;
    std::string data;
    mode_t fileType = AE_IFREG;
    std::string symlinkTarget;
};

bool writeTarFile(const std::filesystem::path& path, const std::vector<TarEntrySpec>& entries,
                  bool gzipFilter = false) {
    struct archive* aw = archive_write_new();
    if (aw == nullptr) {
        return false;
    }
    if (gzipFilter) {
        archive_write_add_filter_gzip(aw);
    }
    archive_write_set_format_pax_restricted(aw);
    if (archive_write_open_filename(aw, path.c_str()) != ARCHIVE_OK) {
        archive_write_free(aw);
        return false;
    }
    for (const TarEntrySpec& spec : entries) {
        struct archive_entry* entry = archive_entry_new();
        archive_entry_set_pathname(entry, spec.name.c_str());
        archive_entry_set_filetype(entry, spec.fileType);
        archive_entry_set_perm(entry, spec.fileType == AE_IFDIR ? 0755 : 0644);
        if (spec.fileType == AE_IFLNK) {
            archive_entry_set_symlink(entry, spec.symlinkTarget.c_str());
            archive_entry_set_size(entry, 0);
        } else if (spec.fileType == AE_IFREG) {
            archive_entry_set_size(entry, static_cast<la_int64_t>(spec.data.size()));
        } else {
            archive_entry_set_size(entry, 0);
        }
        const int hrc = archive_write_header(aw, entry);
        if (hrc != ARCHIVE_OK) {
            archive_entry_free(entry);
            archive_write_close(aw);
            archive_write_free(aw);
            return false;
        }
        if (spec.fileType == AE_IFREG && !spec.data.empty()) {
            archive_write_data(aw, spec.data.data(), spec.data.size());
        }
        archive_entry_free(entry);
    }
    archive_write_close(aw);
    archive_write_free(aw);
    return true;
}

bool writeRawFilteredStream(const std::filesystem::path& path, std::string_view payload,
                            int filterCode) {
    struct archive* aw = archive_write_new();
    if (aw == nullptr) {
        return false;
    }
    int frc = ARCHIVE_FATAL;
    switch (filterCode) {
    case ARCHIVE_FILTER_GZIP:
        frc = archive_write_add_filter_gzip(aw);
        break;
    case ARCHIVE_FILTER_BZIP2:
        frc = archive_write_add_filter_bzip2(aw);
        break;
    case ARCHIVE_FILTER_XZ:
        frc = archive_write_add_filter_xz(aw);
        break;
    case ARCHIVE_FILTER_ZSTD:
        frc = archive_write_add_filter_zstd(aw);
        break;
    default:
        break;
    }
    if (frc != ARCHIVE_OK) {
        archive_write_free(aw);
        return false;
    }
    archive_write_set_format_raw(aw);
    if (archive_write_open_filename(aw, path.c_str()) != ARCHIVE_OK) {
        archive_write_free(aw);
        return false;
    }
    struct archive_entry* entry = archive_entry_new();
    archive_entry_set_pathname(entry, "data");
    archive_entry_set_filetype(entry, AE_IFREG);
    archive_entry_set_size(entry, static_cast<la_int64_t>(payload.size()));
    archive_write_header(aw, entry);
    archive_write_data(aw, payload.data(), payload.size());
    archive_entry_free(entry);
    archive_write_close(aw);
    archive_write_free(aw);
    return true;
}

std::string readFileBytes(const std::filesystem::path& path) {
    std::ifstream ifs(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(ifs)), std::istreambuf_iterator<char>());
}

std::size_t countDirEntries(const std::filesystem::path& dir) {
    std::error_code ec;
    if (!std::filesystem::exists(dir, ec)) {
        return 0U;
    }
    std::size_t count = 0U;
    for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
        (void)entry;
        ++count;
    }
    return count;
}

StagingOptions makeStagingOpts(const std::filesystem::path& baseDir) {
    StagingOptions opts;
    opts.baseDir = baseDir;
    opts.freeReserveBytes = kDefaultFreeReserveBytes;
    opts.statVfsFn = [](const std::filesystem::path&) -> Result<std::uint64_t> {
        return 4ULL * 1024ULL * 1024ULL * 1024ULL;
    };
    return opts;
}

struct ForceJitGuard {
    explicit ForceJitGuard(bool force) {
        detail::setForceJitFailureForTesting(force);
    }
    ~ForceJitGuard() {
        detail::setForceJitFailureForTesting(false);
    }
    ForceJitGuard(const ForceJitGuard&) = delete;
    ForceJitGuard& operator=(const ForceJitGuard&) = delete;
};

} // namespace

class TestArchiveAndScratchpadLimits final : public QObject {
    Q_OBJECT

private slots:
    void supportedArchiveExtensionsAndNotices();
    void singleLayerStreamExtraction();
    void multiEntrySkipsLeadingDirsSymlinksAndShowsBanner();
    void zeroRegularFilesReturnsUnsupportedFormat();
    void rawFormatGatedOffCorruptContainersAndUnsupported();
    void uncompressedCapPreservesPrefixAndUnlinksZeroLines();
    void headerEntryCapRejectsOver1024();
    void highRatioInfoBannerForGzipAndZipDelta();
    void rejectsPathTraversalAndEncryptedEntries();
    void injectableStatVfsLowDiskAndMidStreamDrop();
    void lockedDirEvictionSkipAndQuotaEnforcement();
    void truncatedGzipPrefixRecoveryAndCancelUnlink();
    void scratchpadAllSevenCoreDecoders();
    void scratchpadStageCapAndCancellation();
    void scratchpadDetectLikelyFormatPrecedence();
    void sha256NistVectorsAndPrefixClamp();
    void highlighterValidationCapsAndPrecedence();
    void highlighterRedosStage2LimitsAndJitFallback();
    void stagingDirLifecycleOrphansAndEdgeCases();
    void archiveExtractorRemainingBranches();
    void highlighterRemainingBranches();
    void scratchpadRemainingBranches();
};

void TestArchiveAndScratchpadLimits::supportedArchiveExtensionsAndNotices() {
    QVERIFY(ArchiveExtractor::isSupportedArchivePath("/var/log/app.log.gz"));
    QVERIFY(ArchiveExtractor::isSupportedArchivePath("/var/log/app.log.BZ2"));
    QVERIFY(ArchiveExtractor::isSupportedArchivePath("/var/log/app.log.xz"));
    QVERIFY(ArchiveExtractor::isSupportedArchivePath("/var/log/app.log.zst"));
    QVERIFY(ArchiveExtractor::isSupportedArchivePath("/var/log/bundle.zip"));
    QVERIFY(ArchiveExtractor::isSupportedArchivePath("/var/log/bundle.tar"));
    QVERIFY(ArchiveExtractor::isSupportedArchivePath("/var/log/bundle.tar.gz"));
    QVERIFY(ArchiveExtractor::isSupportedArchivePath("/var/log/bundle.TGZ"));
    QVERIFY(ArchiveExtractor::isSupportedArchivePath("/var/log/bundle.tar.bz2"));
    QVERIFY(ArchiveExtractor::isSupportedArchivePath("/var/log/bundle.tbz2"));
    QVERIFY(ArchiveExtractor::isSupportedArchivePath("/var/log/bundle.tar.xz"));
    QVERIFY(ArchiveExtractor::isSupportedArchivePath("/var/log/bundle.txz"));
    QVERIFY(ArchiveExtractor::isSupportedArchivePath("/var/log/bundle.tar.zst"));
    QVERIFY(ArchiveExtractor::isSupportedArchivePath("/var/log/bundle.tzst"));

    QVERIFY(!ArchiveExtractor::isSupportedArchivePath("/var/log/app.log"));
    QVERIFY(!ArchiveExtractor::isSupportedArchivePath("/var/log/plain.txt"));
    QVERIFY(!ArchiveExtractor::isSupportedArchivePath(".gz"));
    QVERIFY(!ArchiveExtractor::isSupportedArchivePath(""));

    QCOMPARE(ArchiveExtractor::noticeSeverity(kArchiveMultiEntryInfoPrefix),
             ArchiveNoticeSeverity::Info);
    QCOMPARE(ArchiveExtractor::noticeSeverity(kArchiveHighRatioInfoPrefix),
             ArchiveNoticeSeverity::Info);
    QCOMPARE(ArchiveExtractor::noticeSeverity(kArchiveCapTruncationWarning),
             ArchiveNoticeSeverity::Warning);
    QCOMPARE(ArchiveExtractor::noticeSeverity(kArchiveStreamTruncationWarning),
             ArchiveNoticeSeverity::Warning);
}

void TestArchiveAndScratchpadLimits::singleLayerStreamExtraction() {
    ScopedTempDir tmp;
    const std::string expected = "2026-12-20 [INFO] first line\n2026-12-20 [ERROR] second line\n";
    StagingOptions opts = makeStagingOpts(tmp.file("staging"));
    std::stop_source stop;

    // 1. Standard .gz via SyntheticLogGenerator + meta.json + progress + onReady checks.
    const auto gzGenPath = tmp.file("generated.log.gz");
    QVERIFY(SyntheticLogGenerator::generateCompressedArchive(gzGenPath, "gz", 8192, 42));

    bool sawReady = false;
    bool sawComplete = false;
    std::uint64_t finalReportedBytes = 0;
    auto gzRes = ArchiveExtractor::extract(
        gzGenPath, opts,
        [&](std::uint64_t bytes, bool isComplete) {
            finalReportedBytes = bytes;
            if (isComplete) {
                sawComplete = true;
            }
        },
        stop.get_token(), [&](const std::filesystem::path& p) { sawReady = !p.empty(); });
    QVERIFY(isOk(gzRes));
    auto gzHandle = std::get<StagedHandle>(std::move(gzRes));
    QVERIFY(sawReady);
    QVERIFY(sawComplete);
    QCOMPARE(finalReportedBytes, std::uint64_t{8192});
    QVERIFY(gzHandle.isComplete);
    QVERIFY(!gzHandle.truncated);
    QVERIFY(gzHandle.warnings.empty());
    QVERIFY(gzHandle.lockFd.isValid());
    QCOMPARE(readFileBytes(gzHandle.contentPath).size(), std::size_t{8192});
    const std::string metaJson = readFileBytes(gzHandle.dirPath / "meta.json");
    QVERIFY(metaJson.find("\"originalName\": \"generated.log.gz\"") != std::string::npos);

    // 2. Test bz2, xz, and zstd single-layer raw streams (supported by libarchive filters).
    const std::array<std::pair<const char*, int>, 3> filters = {{
        {"sample.log.bz2", ARCHIVE_FILTER_BZIP2},
        {"sample.log.xz", ARCHIVE_FILTER_XZ},
        {"sample.log.zst", ARCHIVE_FILTER_ZSTD},
    }};
    for (const auto& [fileName, filterCode] : filters) {
        const auto streamPath = tmp.file(fileName);
        if (!writeRawFilteredStream(streamPath, expected, filterCode)) {
            continue;
        }
        auto res = ArchiveExtractor::extract(streamPath, opts, {}, stop.get_token());
        QVERIFY(isOk(res));
        auto handle = std::get<StagedHandle>(std::move(res));
        QCOMPARE(readFileBytes(handle.contentPath), expected);
        QVERIFY(!handle.truncated);
        QVERIFY(handle.warnings.empty());
    }

    // 3. Double-compressed .gz.gz must NOT open via raw (single-layer only).
    const std::string innerGz = compressZlibStream(expected, 15 + 16);
    const std::string outerGz = compressZlibStream(innerGz, 15 + 16);
    const auto doubleGzPath = tmp.file("nested.log.gz.gz");
    {
        std::ofstream ofs(doubleGzPath, std::ios::binary | std::ios::trunc);
        ofs.write(outerGz.data(), static_cast<std::streamsize>(outerGz.size()));
    }
    auto doubleRes = ArchiveExtractor::extract(doubleGzPath, opts, {}, stop.get_token());
    QVERIFY(!isOk(doubleRes));
    QCOMPARE(getError(doubleRes).code, ErrorCode::UnsupportedFormat);
}

void TestArchiveAndScratchpadLimits::multiEntrySkipsLeadingDirsSymlinksAndShowsBanner() {
    ScopedTempDir tmp;
    StagingOptions opts = makeStagingOpts(tmp.file("staging"));
    std::stop_source stop;

    // 1. Multi-entry .tar.gz with leading directory + symlink + first regular file + second file.
    const auto tarGzPath = tmp.file("bundle.tar.gz");
    QVERIFY(writeTarFile(tarGzPath,
                         {
                             TarEntrySpec{"logs/", "", AE_IFDIR, ""},
                             TarEntrySpec{"logs/latest.log", "", AE_IFLNK, "first.log"},
                             TarEntrySpec{"logs/first.log", "alpha\nbeta\n", AE_IFREG, ""},
                             TarEntrySpec{"logs/second.log", "ignored\n", AE_IFREG, ""},
                         },
                         true));

    auto tarRes = ArchiveExtractor::extract(tarGzPath, opts, {}, stop.get_token());
    QVERIFY(isOk(tarRes));
    auto tarHandle = std::get<StagedHandle>(std::move(tarRes));
    QVERIFY(!tarHandle.truncated);
    QCOMPARE(readFileBytes(tarHandle.contentPath), std::string("alpha\nbeta\n"));
    QCOMPARE(tarHandle.warnings.size(), std::size_t{1});
    QCOMPARE(ArchiveExtractor::noticeSeverity(tarHandle.warnings[0]), ArchiveNoticeSeverity::Info);
    QVERIFY(tarHandle.warnings[0].find(kArchiveMultiEntryInfoPrefix) == 0U);

    // 2. Multi-entry .zip with leading directory + symlink + first regular file + second file.
    const auto zipPath = tmp.file("bundle.zip");
    QVERIFY(writeZipFile(
        zipPath, {
                     ZipSpec{"logs/", "", true, false, false, false},
                     ZipSpec{"logs/link", "first.log", false, true, false, false},
                     ZipSpec{"logs/first.log", "zip-one\nzip-two\n", false, false, true, false},
                     ZipSpec{"logs/second.log", "second\n", false, false, true, false},
                 }));

    auto zipRes = ArchiveExtractor::extract(zipPath, opts, {}, stop.get_token());
    QVERIFY(isOk(zipRes));
    auto zipHandle = std::get<StagedHandle>(std::move(zipRes));
    QVERIFY(!zipHandle.truncated);
    QCOMPARE(readFileBytes(zipHandle.contentPath), std::string("zip-one\nzip-two\n"));
    QCOMPARE(zipHandle.warnings.size(), std::size_t{1});
    QCOMPARE(ArchiveExtractor::noticeSeverity(zipHandle.warnings[0]), ArchiveNoticeSeverity::Info);
    QVERIFY(zipHandle.warnings[0].find(kArchiveMultiEntryInfoPrefix) == 0U);
}

void TestArchiveAndScratchpadLimits::zeroRegularFilesReturnsUnsupportedFormat() {
    ScopedTempDir tmp;
    StagingOptions opts = makeStagingOpts(tmp.file("staging"));
    std::stop_source stop;

    const auto onlyDirsTar = tmp.file("only_dirs.tar");
    QVERIFY(writeTarFile(onlyDirsTar, {
                                          TarEntrySpec{"dirA/", "", AE_IFDIR, ""},
                                          TarEntrySpec{"dirA/sym", "", AE_IFLNK, "dirA"},
                                      }));

    auto res = ArchiveExtractor::extract(onlyDirsTar, opts, {}, stop.get_token());
    QVERIFY(!isOk(res));
    QCOMPARE(getError(res).code, ErrorCode::UnsupportedFormat);
}

void TestArchiveAndScratchpadLimits::rawFormatGatedOffCorruptContainersAndUnsupported() {
    ScopedTempDir tmp;
    StagingOptions opts = makeStagingOpts(tmp.file("staging"));
    std::stop_source stop;

    // 1. Corrupt .tar must return ArchiveCorrupt (never synthetic "data" via raw format).
    const auto corruptTar = tmp.file("corrupt.tar");
    {
        std::ofstream ofs(corruptTar, std::ios::binary | std::ios::trunc);
        ofs << "this is not a valid tar archive header at all\n";
    }
    auto tarRes = ArchiveExtractor::extract(corruptTar, opts, {}, stop.get_token());
    QVERIFY(!isOk(tarRes));
    QCOMPARE(getError(tarRes).code, ErrorCode::ArchiveCorrupt);

    // 2. Corrupt .tar.gz (valid gzip wrapping non-tar text) must return ArchiveCorrupt.
    const auto corruptTgz = tmp.file("corrupt.tar.gz");
    QVERIFY(writeRawFilteredStream(corruptTgz, "valid gzip stream but definitely not a tar\n",
                                   ARCHIVE_FILTER_GZIP));
    auto tgzRes = ArchiveExtractor::extract(corruptTgz, opts, {}, stop.get_token());
    QVERIFY(!isOk(tgzRes));
    QCOMPARE(getError(tgzRes).code, ErrorCode::ArchiveCorrupt);

    // 3. Corrupt .zip must return ArchiveCorrupt.
    const auto corruptZip = tmp.file("corrupt.zip");
    {
        std::ofstream ofs(corruptZip, std::ios::binary | std::ios::trunc);
        ofs << "PK\x03\x04corrupted zip payload that cannot parse\n";
    }
    auto zipRes = ArchiveExtractor::extract(corruptZip, opts, {}, stop.get_token());
    QVERIFY(!isOk(zipRes));
    QCOMPARE(getError(zipRes).code, ErrorCode::ArchiveCorrupt);

    // 4. Plain text / unsupported format must return UnsupportedFormat.
    const auto plainTxt = tmp.file("plain.txt");
    {
        std::ofstream ofs(plainTxt, std::ios::binary | std::ios::trunc);
        ofs << "just plain uncompressed text\n";
    }
    auto txtRes = ArchiveExtractor::extract(plainTxt, opts, {}, stop.get_token());
    QVERIFY(!isOk(txtRes));
    QCOMPARE(getError(txtRes).code, ErrorCode::UnsupportedFormat);

    // 5. Missing file -> NotFound; directory -> InvalidInput.
    auto missingRes =
        ArchiveExtractor::extract(tmp.file("does_not_exist.gz"), opts, {}, stop.get_token());
    QVERIFY(!isOk(missingRes));
    QCOMPARE(getError(missingRes).code, ErrorCode::NotFound);

    auto dirRes = ArchiveExtractor::extract(tmp.path(), opts, {}, stop.get_token());
    QVERIFY(!isOk(dirRes));
    QCOMPARE(getError(dirRes).code, ErrorCode::InvalidInput);
}

void TestArchiveAndScratchpadLimits::uncompressedCapPreservesPrefixAndUnlinksZeroLines() {
    ScopedTempDir tmp;
    std::stop_source stop;

    // 1. Cap breach after >= 1 complete line stops at last complete '\n' with persistent warning.
    const auto gzPath = tmp.file("capped.log.gz");
    const std::string payload = "line0\nline1\nline2_partial_tail\n";
    QVERIFY(writeRawFilteredStream(gzPath, payload, ARCHIVE_FILTER_GZIP));

    StagingOptions opts = makeStagingOpts(tmp.file("staging1"));
    opts.maxUncompressedBytes = 16; // "line0\nline1\nline" -> preserves "line0\nline1\n" (12 B).
    auto res = ArchiveExtractor::extract(gzPath, opts, {}, stop.get_token());
    QVERIFY(isOk(res));
    auto handle = std::get<StagedHandle>(std::move(res));
    QVERIFY(handle.truncated);
    QCOMPARE(readFileBytes(handle.contentPath), std::string("line0\nline1\n"));
    QCOMPARE(handle.warnings.size(), std::size_t{1});
    QCOMPARE(ArchiveExtractor::noticeSeverity(handle.warnings[0]), ArchiveNoticeSeverity::Warning);
    QCOMPARE(handle.warnings[0], std::string(kArchiveCapTruncationWarning));

    // 2. Cap breach with zero complete lines unlinks staging directory and returns error.
    const auto noNlPath = tmp.file("no_newline.log.gz");
    QVERIFY(writeRawFilteredStream(noNlPath, "ABCDEFGHIJKLMNOPQRSTUVWXYZ_NO_NEWLINE",
                                   ARCHIVE_FILTER_GZIP));
    const auto staging2 = tmp.file("staging2");
    StagingOptions opts2 = makeStagingOpts(staging2);
    opts2.maxUncompressedBytes = 10;
    auto res2 = ArchiveExtractor::extract(noNlPath, opts2, {}, stop.get_token());
    QVERIFY(!isOk(res2));
    QCOMPARE(getError(res2).code, ErrorCode::ArchiveCapExceeded);
    QCOMPARE(countDirEntries(staging2), std::size_t{0});
}

void TestArchiveAndScratchpadLimits::headerEntryCapRejectsOver1024() {
    ScopedTempDir tmp;
    StagingOptions opts = makeStagingOpts(tmp.file("staging"));
    std::stop_source stop;

    // 1,025 leading directories + 1 regular file -> exceeds 1,024 header-entry cap.
    std::vector<TarEntrySpec> tooMany;
    tooMany.reserve(1026U);
    for (int i = 0; i < 1025; ++i) {
        std::string name = "d";
        name += std::to_string(i);
        name += '/';
        tooMany.push_back(TarEntrySpec{std::move(name), "", AE_IFDIR, ""});
    }
    tooMany.push_back(TarEntrySpec{"final.log", "reached\n", AE_IFREG, ""});
    const auto overCapTar = tmp.file("over_1024.tar");
    QVERIFY(writeTarFile(overCapTar, tooMany));

    auto overRes = ArchiveExtractor::extract(overCapTar, opts, {}, stop.get_token());
    QVERIFY(!isOk(overRes));
    QCOMPARE(getError(overRes).code, ErrorCode::ArchiveCapExceeded);

    // Exactly 1,023 leading directories + 1 regular file (= 1,024 headers) succeeds.
    std::vector<TarEntrySpec> atCap;
    atCap.reserve(1024U);
    for (int i = 0; i < 1023; ++i) {
        std::string name = "ok";
        name += std::to_string(i);
        name += '/';
        atCap.push_back(TarEntrySpec{std::move(name), "", AE_IFDIR, ""});
    }
    atCap.push_back(TarEntrySpec{"ok.log", "within cap\n", AE_IFREG, ""});
    const auto atCapTar = tmp.file("at_1024.tar");
    QVERIFY(writeTarFile(atCapTar, atCap));

    auto okRes = ArchiveExtractor::extract(atCapTar, opts, {}, stop.get_token());
    QVERIFY(isOk(okRes));
    auto okHandle = std::get<StagedHandle>(std::move(okRes));
    QCOMPARE(readFileBytes(okHandle.contentPath), std::string("within cap\n"));
}

void TestArchiveAndScratchpadLimits::highRatioInfoBannerForGzipAndZipDelta() {
    ScopedTempDir tmp;
    StagingOptions opts = makeStagingOpts(tmp.file("staging"));
    std::stop_source stop;

    constexpr std::uint64_t kUncompressed = 18ULL * 1024ULL * 1024ULL; // > 16 MiB threshold.

    // 1. High-ratio .gz (> 200:1 after 16 MiB): info banner emitted, extraction does NOT abort.
    const auto gzBomb = tmp.file("high_ratio.log.gz");
    QVERIFY(SyntheticLogGenerator::generateHighRatioGzip(gzBomb, kUncompressed));
    auto gzRes = ArchiveExtractor::extract(gzBomb, opts, {}, stop.get_token());
    QVERIFY(isOk(gzRes));
    auto gzHandle = std::get<StagedHandle>(std::move(gzRes));
    QVERIFY(!gzHandle.truncated);
    QCOMPARE(std::filesystem::file_size(gzHandle.contentPath),
             static_cast<std::uintmax_t>(kUncompressed));
    bool foundGzRatioBanner = false;
    for (const std::string& w : gzHandle.warnings) {
        if (w.find(kArchiveHighRatioInfoPrefix) == 0U &&
            ArchiveExtractor::noticeSeverity(w) == ArchiveNoticeSeverity::Info) {
            foundGzRatioBanner = true;
        }
    }
    QVERIFY(foundGzRatioBanner);

    // 2. High-ratio .zip (> 200:1 via entry/archive-read delta after 16 MiB) with a leading
    // directory to ensure delta subtracts pre-entry bytes cleanly.
    std::string zipPayload(kUncompressed, 'A');
    for (std::size_t i = 255U; i < zipPayload.size(); i += 256U) {
        zipPayload[i] = '\n';
    }
    const auto zipBomb = tmp.file("high_ratio.zip");
    QVERIFY(
        writeZipFile(zipBomb, {
                                  ZipSpec{"logs/", "", true, false, false, false},
                                  ZipSpec{"logs/dense.log", zipPayload, false, false, true, false},
                              }));

    auto zipRes = ArchiveExtractor::extract(zipBomb, opts, {}, stop.get_token());
    QVERIFY(isOk(zipRes));
    auto zipHandle = std::get<StagedHandle>(std::move(zipRes));
    QVERIFY(!zipHandle.truncated);
    QCOMPARE(std::filesystem::file_size(zipHandle.contentPath),
             static_cast<std::uintmax_t>(kUncompressed));
    bool foundZipRatioBanner = false;
    for (const std::string& w : zipHandle.warnings) {
        if (w.find(kArchiveHighRatioInfoPrefix) == 0U &&
            ArchiveExtractor::noticeSeverity(w) == ArchiveNoticeSeverity::Info) {
            foundZipRatioBanner = true;
        }
    }
    QVERIFY(foundZipRatioBanner);
}

void TestArchiveAndScratchpadLimits::rejectsPathTraversalAndEncryptedEntries() {
    ScopedTempDir tmp;
    StagingOptions opts = makeStagingOpts(tmp.file("staging"));
    std::stop_source stop;

    // 1. ".." path traversal in .tar.
    const auto dotDotTar = tmp.file("dotdot.tar");
    QVERIFY(writeTarFile(dotDotTar, {TarEntrySpec{"../escape.log", "nope\n", AE_IFREG, ""}}));
    auto res1 = ArchiveExtractor::extract(dotDotTar, opts, {}, stop.get_token());
    QVERIFY(!isOk(res1));
    QCOMPARE(getError(res1).code, ErrorCode::InvalidInput);

    // 2. Nested ".." segment in .tar.
    const auto nestedDotDotTar = tmp.file("nested_dotdot.tar");
    QVERIFY(writeTarFile(nestedDotDotTar,
                         {TarEntrySpec{"a/b/../../escape.log", "nope\n", AE_IFREG, ""}}));
    auto res2 = ArchiveExtractor::extract(nestedDotDotTar, opts, {}, stop.get_token());
    QVERIFY(!isOk(res2));
    QCOMPARE(getError(res2).code, ErrorCode::InvalidInput);

    // 3. Leading "/" absolute path in .tar.
    const auto absTar = tmp.file("abs.tar");
    QVERIFY(writeTarFile(absTar, {TarEntrySpec{"/etc/passwd", "root:x:0:0\n", AE_IFREG, ""}}));
    auto res3 = ArchiveExtractor::extract(absTar, opts, {}, stop.get_token());
    QVERIFY(!isOk(res3));
    QCOMPARE(getError(res3).code, ErrorCode::InvalidInput);

    // 4. ".." and leading "/" in .zip.
    const auto dotDotZip = tmp.file("dotdot.zip");
    QVERIFY(writeZipFile(dotDotZip, {ZipSpec{"../evil.log", "x\n", false, false, false, false}}));
    auto res4 = ArchiveExtractor::extract(dotDotZip, opts, {}, stop.get_token());
    QVERIFY(!isOk(res4));
    QCOMPARE(getError(res4).code, ErrorCode::InvalidInput);

    const auto absZip = tmp.file("abs.zip");
    QVERIFY(writeZipFile(absZip, {ZipSpec{"/abs.log", "x\n", false, false, false, false}}));
    auto res5 = ArchiveExtractor::extract(absZip, opts, {}, stop.get_token());
    QVERIFY(!isOk(res5));
    QCOMPARE(getError(res5).code, ErrorCode::InvalidInput);

    // 5. Encrypted .zip entry rejected with UnsupportedFormat.
    const auto encZip = tmp.file("encrypted.zip");
    QVERIFY(
        writeZipFile(encZip, {ZipSpec{"secret.log", "encrypted\n", false, false, false, true}}));
    auto res6 = ArchiveExtractor::extract(encZip, opts, {}, stop.get_token());
    QVERIFY(!isOk(res6));
    QCOMPARE(getError(res6).code, ErrorCode::UnsupportedFormat);
}

void TestArchiveAndScratchpadLimits::injectableStatVfsLowDiskAndMidStreamDrop() {
    ScopedTempDir tmp;
    std::stop_source stop;

    const auto gzPath = tmp.file("disk.log.gz");
    QVERIFY(writeRawFilteredStream(gzPath, "line1\nline2\nline3_cut_here\n", ARCHIVE_FILTER_GZIP));

    // 1. Below 512 MiB free reserve upfront -> OutOfSpace, no leftover staging directory.
    const auto stagingLow = tmp.file("staging_low");
    StagingOptions lowOpts = makeStagingOpts(stagingLow);
    lowOpts.freeReserveBytes = kDefaultFreeReserveBytes;
    lowOpts.statVfsFn = [](const std::filesystem::path&) -> Result<std::uint64_t> {
        return 100ULL * 1024ULL * 1024ULL;
    };
    auto lowRes = ArchiveExtractor::extract(gzPath, lowOpts, {}, stop.get_token());
    QVERIFY(!isOk(lowRes));
    QCOMPARE(getError(lowRes).code, ErrorCode::OutOfSpace);
    QCOMPARE(countDirEntries(stagingLow), std::size_t{0});

    // 2. Free space drops during extraction: allows 15 bytes above reserve -> preserves 12 B.
    int statCalls = 0;
    StagingOptions midOpts = makeStagingOpts(tmp.file("staging_mid"));
    midOpts.freeReserveBytes = kDefaultFreeReserveBytes;
    midOpts.statVfsFn = [&](const std::filesystem::path&) -> Result<std::uint64_t> {
        ++statCalls;
        if (statCalls == 1) {
            return kDefaultFreeReserveBytes + (1024ULL * 1024ULL);
        }
        return kDefaultFreeReserveBytes + 15ULL;
    };
    auto midRes = ArchiveExtractor::extract(gzPath, midOpts, {}, stop.get_token());
    QVERIFY(isOk(midRes));
    auto midHandle = std::get<StagedHandle>(std::move(midRes));
    QVERIFY(midHandle.truncated);
    QCOMPARE(readFileBytes(midHandle.contentPath), std::string("line1\nline2\n"));
    QCOMPARE(midHandle.warnings.size(), std::size_t{1});
    QCOMPARE(midHandle.warnings[0], std::string(kArchiveCapTruncationWarning));

    // 3. Free space drops to zero writable bytes before first complete line -> OutOfSpace + unlink.
    int statCalls2 = 0;
    const auto stagingZero = tmp.file("staging_zero");
    StagingOptions zeroOpts = makeStagingOpts(stagingZero);
    zeroOpts.freeReserveBytes = kDefaultFreeReserveBytes;
    zeroOpts.statVfsFn = [&](const std::filesystem::path&) -> Result<std::uint64_t> {
        ++statCalls2;
        if (statCalls2 == 1) {
            return kDefaultFreeReserveBytes + (1024ULL * 1024ULL);
        }
        return kDefaultFreeReserveBytes - 1ULL;
    };
    auto zeroRes = ArchiveExtractor::extract(gzPath, zeroOpts, {}, stop.get_token());
    QVERIFY(!isOk(zeroRes));
    QCOMPARE(getError(zeroRes).code, ErrorCode::OutOfSpace);
    QCOMPARE(countDirEntries(stagingZero), std::size_t{0});
}

void TestArchiveAndScratchpadLimits::lockedDirEvictionSkipAndQuotaEnforcement() {
    ScopedTempDir tmp;
    const auto baseDir = tmp.file("staging");
    std::stop_source stop;

    const auto gz1 = tmp.file("first.log.gz");
    const std::string payload1(4096U, 'L');
    QVERIFY(writeRawFilteredStream(gz1, payload1 + "\n", ARCHIVE_FILTER_GZIP));

    StagingOptions opts = makeStagingOpts(baseDir);
    auto lockedRes = ArchiveExtractor::extract(gz1, opts, {}, stop.get_token());
    QVERIFY(isOk(lockedRes));
    auto lockedHandle = std::get<StagedHandle>(std::move(lockedRes));
    QVERIFY(lockedHandle.lockFd.isValid());

    // Create an older unlocked staging directory that should be evicted when quota is tight.
    const auto unlockedDir = baseDir / "1-1-00000000000000000000000000000001";
    std::filesystem::create_directories(unlockedDir);
    {
        std::ofstream lockFile(unlockedDir / ".lock");
        lockFile << "";
        std::ofstream content(unlockedDir / "content.log", std::ios::binary);
        content << std::string(4096U, 'U');
    }
    const auto oldTime = std::filesystem::file_time_type::clock::now() - std::chrono::hours(1);
    std::filesystem::last_write_time(unlockedDir, oldTime);

    // Evict down to 5000 bytes: unlocked dir is evicted, locked dir is skipped and survives.
    auto remainingRes = StagingDir::evictToQuota(5000U, baseDir);
    QVERIFY(isOk(remainingRes));
    QVERIFY(!std::filesystem::exists(unlockedDir));
    QVERIFY(std::filesystem::exists(lockedHandle.dirPath));
    QVERIFY(std::get<std::uint64_t>(remainingRes) >= 4096U);

    // Tight quota completely consumed by locked tab rejects new archive extraction upfront.
    const auto gz2 = tmp.file("second.log.gz");
    QVERIFY(writeRawFilteredStream(gz2, "second\n", ARCHIVE_FILTER_GZIP));
    StagingOptions tightOpts = makeStagingOpts(baseDir);
    tightOpts.cacheQuotaBytes = 2048U;
    auto rejectedRes = ArchiveExtractor::extract(gz2, tightOpts, {}, stop.get_token());
    QVERIFY(!isOk(rejectedRes));
    QCOMPARE(getError(rejectedRes).code, ErrorCode::OutOfSpace);
    QVERIFY(std::filesystem::exists(lockedHandle.dirPath));
}

void TestArchiveAndScratchpadLimits::truncatedGzipPrefixRecoveryAndCancelUnlink() {
    ScopedTempDir tmp;
    std::stop_source stop;

    // 1. Truncated .gz with multiple complete lines recovers complete prefix lines + warning.
    std::string lines;
    for (int i = 0; i < 4000; ++i) {
        lines += "2026-12-20T00:00:00Z [INFO] seq=";
        lines += std::to_string(i);
        lines += " payload=abcdefghijklmnopqrstuvwxyz0123456789\n";
    }
    const std::string fullGz = compressZlibStream(lines, 15 + 16);
    QVERIFY(fullGz.size() > 2048U);
    const auto truncGzPath = tmp.file("truncated_lines.log.gz");
    {
        std::ofstream ofs(truncGzPath, std::ios::binary | std::ios::trunc);
        ofs.write(fullGz.data(), static_cast<std::streamsize>(fullGz.size() / 2U));
    }

    StagingOptions opts = makeStagingOpts(tmp.file("staging_trunc"));
    auto truncRes = ArchiveExtractor::extract(truncGzPath, opts, {}, stop.get_token());
    QVERIFY(isOk(truncRes));
    auto truncHandle = std::get<StagedHandle>(std::move(truncRes));
    QVERIFY(truncHandle.truncated);
    const std::string recovered = readFileBytes(truncHandle.contentPath);
    QVERIFY(!recovered.empty());
    QCOMPARE(recovered.back(), '\n');
    QVERIFY(lines.compare(0, recovered.size(), recovered) == 0);
    QVERIFY(recovered.size() < lines.size());
    QVERIFY(!truncHandle.warnings.empty());
    QCOMPARE(truncHandle.warnings.back(), std::string(kArchiveStreamTruncationWarning));
    QCOMPARE(ArchiveExtractor::noticeSeverity(truncHandle.warnings.back()),
             ArchiveNoticeSeverity::Warning);

    // 2. Truncated .gz containing zero newlines (using SyntheticLogGenerator) -> ArchiveCorrupt
    // and staging dir unlinked.
    const auto zeroLineGz = tmp.file("truncated_nonl.log.gz");
    QVERIFY(SyntheticLogGenerator::generateTruncatedGzip(zeroLineGz, 1024ULL * 1024ULL, 400U));
    const auto stagingNoNl = tmp.file("staging_trunc_nonl");
    auto noNlRes =
        ArchiveExtractor::extract(zeroLineGz, makeStagingOpts(stagingNoNl), {}, stop.get_token());
    QVERIFY(!isOk(noNlRes));
    QCOMPARE(getError(noNlRes).code, ErrorCode::ArchiveCorrupt);
    QCOMPARE(countDirEntries(stagingNoNl), std::size_t{0});

    // 3. Cancellation mid-extraction returns Cancelled and unlinks staging dir.
    const auto cancelGz = tmp.file("cancel.log.gz");
    QVERIFY(SyntheticLogGenerator::generateCompressedArchive(cancelGz, "gz", 1024ULL * 1024ULL, 7));
    const auto stagingCancel = tmp.file("staging_cancel");
    std::stop_source cancelSource;
    auto cancelRes = ArchiveExtractor::extract(
        cancelGz, makeStagingOpts(stagingCancel),
        [&](std::uint64_t bytes, bool /*isComplete*/) {
            if (bytes > 0U) {
                cancelSource.request_stop();
            }
        },
        cancelSource.get_token());
    QVERIFY(!isOk(cancelRes));
    QCOMPARE(getError(cancelRes).code, ErrorCode::Cancelled);
    QCOMPARE(countDirEntries(stagingCancel), std::size_t{0});
}

void TestArchiveAndScratchpadLimits::scratchpadAllSevenCoreDecoders() {
    // Verify metadata helpers for all 9 steps.
    QVERIFY(!isCoreDecoderStep(DecoderStepKind::JsonFormat));
    QVERIFY(!isCoreDecoderStep(DecoderStepKind::XmlFormat));
    QVERIFY(isCoreDecoderStep(DecoderStepKind::Base64Decode));
    QVERIFY(isCoreDecoderStep(DecoderStepKind::GzipZlibInflate));
    QVERIFY(!decoderStepName(DecoderStepKind::JwtSplit).empty());
    {
        auto jsonRes = applyTransform(DecoderStepKind::JsonFormat, "{}");
        QVERIFY(!isOk(jsonRes));
        QCOMPARE(getError(jsonRes).code, ErrorCode::UnsupportedFormat);
        auto xmlRes = applyTransform(DecoderStepKind::XmlFormat, "<a/>");
        QVERIFY(!isOk(xmlRes));
        QCOMPARE(getError(xmlRes).code, ErrorCode::UnsupportedFormat);
    }

    // 1. Base64Decode: standard, URL-safe, whitespace, unpadded, binary NUL, invalid inputs.
    {
        auto res = applyTransform(DecoderStepKind::Base64Decode, "SGVs\r\nbG8s\tIFdvcmxkIQ==");
        QVERIFY(isOk(res));
        QCOMPARE(std::get<std::string>(res), std::string("Hello, World!"));

        // URL-safe (- and _) without '=' padding, decoding to bytes with 0xFB/0xFF/0x00.
        auto urlSafe = applyTransform(DecoderStepKind::Base64Decode, "-_8A");
        QVERIFY(isOk(urlSafe));
        const std::string expectedBin({static_cast<char>(0xFB), static_cast<char>(0xFF), '\0'});
        QCOMPARE(std::get<std::string>(urlSafe), expectedBin);

        auto unpadded = applyTransform(DecoderStepKind::Base64Decode, "SGVsbG8");
        QVERIFY(isOk(unpadded));
        QCOMPARE(std::get<std::string>(unpadded), std::string("Hello"));

        QCOMPARE(getError(applyTransform(DecoderStepKind::Base64Decode, "A")).code,
                 ErrorCode::DecodeError);
        QCOMPARE(getError(applyTransform(DecoderStepKind::Base64Decode, "SGVsbG8==")).code,
                 ErrorCode::DecodeError);
        QCOMPARE(getError(applyTransform(DecoderStepKind::Base64Decode, "SGVs=bG8")).code,
                 ErrorCode::DecodeError);
        QCOMPARE(getError(applyTransform(DecoderStepKind::Base64Decode, "SGVs$G8=")).code,
                 ErrorCode::DecodeError);
    }

    // 2. UrlDecode: %XX, '+' -> space, binary %00, invalid escapes.
    {
        auto res = applyTransform(DecoderStepKind::UrlDecode, "hello+world%21%20%2f%3A%00");
        QVERIFY(isOk(res));
        const std::string expected = std::string("hello world! /:") + std::string(1U, '\0');
        QCOMPARE(std::get<std::string>(res), expected);

        QCOMPARE(getError(applyTransform(DecoderStepKind::UrlDecode, "abc%2")).code,
                 ErrorCode::DecodeError);
        QCOMPARE(getError(applyTransform(DecoderStepKind::UrlDecode, "abc%ZZ")).code,
                 ErrorCode::DecodeError);
    }

    // 3. HexToUtf8: 0x prefixes, whitespace, colons, odd nybbles, invalid chars.
    {
        auto res1 = applyTransform(DecoderStepKind::HexToUtf8, "0x48 0X65 6c:6c:6F");
        QVERIFY(isOk(res1));
        QCOMPARE(std::get<std::string>(res1), std::string("Hello"));

        QCOMPARE(getError(applyTransform(DecoderStepKind::HexToUtf8, "abc")).code,
                 ErrorCode::DecodeError);
        QCOMPARE(getError(applyTransform(DecoderStepKind::HexToUtf8, "a:bb")).code,
                 ErrorCode::DecodeError);
        QCOMPARE(getError(applyTransform(DecoderStepKind::HexToUtf8, "0x")).code,
                 ErrorCode::DecodeError);
        QCOMPARE(getError(applyTransform(DecoderStepKind::HexToUtf8, "48gg")).code,
                 ErrorCode::DecodeError);
    }

    // 4. JwtSplit: 3-part with Bearer prefix, 2-part, invalid token.
    {
        // {"alg":"HS256","typ":"JWT"} . {"sub":"123"} . sig-part_1
        const std::string jwt3 =
            "Bearer eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9.eyJzdWIiOiIxMjMifQ.sig-part_1";
        auto res3 = applyTransform(DecoderStepKind::JwtSplit, jwt3);
        QVERIFY(isOk(res3));
        QCOMPARE(std::get<std::string>(res3),
                 std::string("HEADER:\n{\"alg\":\"HS256\",\"typ\":\"JWT\"}\n"
                             "PAYLOAD:\n{\"sub\":\"123\"}\n"
                             "SIGNATURE (UNVERIFIED):\nsig-part_1"));

        const std::string jwt2 = "eyJhbGciOiJub25lIn0.eyJzdWIiOiI0MiJ9";
        auto res2 = applyTransform(DecoderStepKind::JwtSplit, jwt2);
        QVERIFY(isOk(res2));
        QCOMPARE(std::get<std::string>(res2),
                 std::string("HEADER:\n{\"alg\":\"none\"}\nPAYLOAD:\n{\"sub\":\"42\"}"));

        QCOMPARE(getError(applyTransform(DecoderStepKind::JwtSplit, "not-a-jwt")).code,
                 ErrorCode::DecodeError);
        QCOMPARE(getError(applyTransform(DecoderStepKind::JwtSplit, "a.b.c.d")).code,
                 ErrorCode::DecodeError);
        // Valid Base64URL header that is not JSON must fail.
        QCOMPARE(getError(applyTransform(DecoderStepKind::JwtSplit, "SGVsbG8.eyJzdWIiOjF9")).code,
                 ErrorCode::DecodeError);
    }

    // 5. HtmlEntityDecode: core named + numeric dec/hex + unknown/invalid passthrough.
    {
        const std::string input = "&lt;tag attr=&quot;a&apos;b&quot;&gt;x&amp;y&nbsp;&#65;&#x1F600;"
                                  "&unknown;&#0;&#xD800;&#x110000;";
        auto res = applyTransform(DecoderStepKind::HtmlEntityDecode, input);
        QVERIFY(isOk(res));
        const std::string expected = "<tag attr=\"a'b\">x&y\xC2\xA0"
                                     "A\xF0\x9F\x98\x80&unknown;&#0;&#xD800;&#x110000;";
        QCOMPARE(std::get<std::string>(res), expected);
    }

    // 6. UnixTimestampFormat: 10 / 13 / 16 / 19 digits + rejections.
    {
        auto s10 = applyTransform(DecoderStepKind::UnixTimestampFormat, " 1700000000 ");
        QVERIFY(isOk(s10));
        QVERIFY(std::get<std::string>(s10).rfind("2023-11-14T22:13:20Z (", 0) == 0U);
        QCOMPARE(std::get<std::string>(s10).back(), ')');

        auto s13 = applyTransform(DecoderStepKind::UnixTimestampFormat, "1700000000123");
        QVERIFY(isOk(s13));
        QVERIFY(std::get<std::string>(s13).rfind("2023-11-14T22:13:20.123Z (", 0) == 0U);

        auto s16 = applyTransform(DecoderStepKind::UnixTimestampFormat, "1700000000123456");
        QVERIFY(isOk(s16));
        QVERIFY(std::get<std::string>(s16).rfind("2023-11-14T22:13:20.123456Z (", 0) == 0U);

        auto s19 = applyTransform(DecoderStepKind::UnixTimestampFormat, "1700000000123456789");
        QVERIFY(isOk(s19));
        QVERIFY(std::get<std::string>(s19).rfind("2023-11-14T22:13:20.123456789Z (", 0) == 0U);

        QCOMPARE(getError(applyTransform(DecoderStepKind::UnixTimestampFormat, "12345")).code,
                 ErrorCode::DecodeError);
        QCOMPARE(getError(applyTransform(DecoderStepKind::UnixTimestampFormat, "170000000a")).code,
                 ErrorCode::DecodeError);
    }

    // 7. GzipZlibInflate: gzip, zlib, raw deflate (-15), concatenated gzip, invalid/truncated.
    {
        const std::string text = "Scratchpad inflate test payload 0123456789!";
        const std::string gz = compressZlibStream(text, 15 + 16);
        const std::string zl = compressZlibStream(text, 15);
        const std::string raw = compressZlibStream(text, -15);

        auto rGz = applyTransform(DecoderStepKind::GzipZlibInflate, gz);
        QVERIFY(isOk(rGz));
        QCOMPARE(std::get<std::string>(rGz), text);

        auto rZl = applyTransform(DecoderStepKind::GzipZlibInflate, zl);
        QVERIFY(isOk(rZl));
        QCOMPARE(std::get<std::string>(rZl), text);

        auto rRaw = applyTransform(DecoderStepKind::GzipZlibInflate, raw);
        QVERIFY(isOk(rRaw));
        QCOMPARE(std::get<std::string>(rRaw), text);

        // Concatenated gzip members.
        const std::string concatGz =
            compressZlibStream("part1-", 15 + 16) + compressZlibStream("part2", 15 + 16);
        auto rConcat = applyTransform(DecoderStepKind::GzipZlibInflate, concatGz);
        QVERIFY(isOk(rConcat));
        QCOMPARE(std::get<std::string>(rConcat), std::string("part1-part2"));

        QCOMPARE(getError(applyTransform(DecoderStepKind::GzipZlibInflate, "not compressed")).code,
                 ErrorCode::DecodeError);
        QCOMPARE(
            getError(applyTransform(DecoderStepKind::GzipZlibInflate, gz.substr(0, gz.size() / 2U)))
                .code,
            ErrorCode::DecodeError);
    }
}

void TestArchiveAndScratchpadLimits::scratchpadStageCapAndCancellation() {
    // 1. Gzip bomb expanding to 18 MiB (> 16 MiB cap) returns StageCapExceeded during inflate.
    ScopedTempDir tmp;
    const auto bombPath = tmp.file("bomb.gz");
    QVERIFY(SyntheticLogGenerator::generateHighRatioGzip(bombPath, 18ULL * 1024ULL * 1024ULL));
    const std::string bombBytes = readFileBytes(bombPath);
    auto inflateBomb = applyTransform(DecoderStepKind::GzipZlibInflate, bombBytes);
    QVERIFY(!isOk(inflateBomb));
    QCOMPARE(getError(inflateBomb).code, ErrorCode::StageCapExceeded);

    // 2. UrlDecode / HtmlEntityDecode / Base64Decode exceeding 16 MiB cap return StageCapExceeded.
    const std::string over16MiB(kMaxScratchpadStageBytes + 64U, 'A');
    QCOMPARE(getError(applyTransform(DecoderStepKind::UrlDecode, over16MiB)).code,
             ErrorCode::StageCapExceeded);
    QCOMPARE(getError(applyTransform(DecoderStepKind::HtmlEntityDecode, over16MiB)).code,
             ErrorCode::StageCapExceeded);

    // 22 MiB of 'A' decodes to ~16.5 MiB in Base64 -> StageCapExceeded.
    const std::string b64Over(22ULL * 1024ULL * 1024ULL, 'A');
    QCOMPARE(getError(applyTransform(DecoderStepKind::Base64Decode, b64Over)).code,
             ErrorCode::StageCapExceeded);

    // 3. Cancellation via std::stop_token.
    std::stop_source stop;
    stop.request_stop();
    QCOMPARE(
        getError(applyTransform(DecoderStepKind::Base64Decode, "SGVsbG8=", stop.get_token())).code,
        ErrorCode::Cancelled);
    QCOMPARE(getError(applyTransform(DecoderStepKind::GzipZlibInflate, bombBytes, stop.get_token()))
                 .code,
             ErrorCode::Cancelled);
}

void TestArchiveAndScratchpadLimits::scratchpadDetectLikelyFormatPrecedence() {
    // Order: JWT -> JSON -> XML -> Gzip/Zlib -> UnixTimestamp -> Hex -> Base64 -> URL -> HTML.
    QCOMPARE(detectLikelyFormat(""), std::nullopt);
    QCOMPARE(detectLikelyFormat("   \t\n  "), std::nullopt);
    QCOMPARE(detectLikelyFormat("plain log message without markers"), std::nullopt);

    // JWT beats Base64.
    QCOMPARE(detectLikelyFormat("eyJhbGciOiJIUzI1NiJ9.eyJzdWIiOiIxIn0.abc"),
             std::optional<DecoderStepKind>(DecoderStepKind::JwtSplit));
    // JSON.
    QCOMPARE(detectLikelyFormat("  {\"key\": [1, 2, 3]}  "),
             std::optional<DecoderStepKind>(DecoderStepKind::JsonFormat));
    // XML beats HTML entities.
    QCOMPARE(detectLikelyFormat("<root>a &amp; b</root>"),
             std::optional<DecoderStepKind>(DecoderStepKind::XmlFormat));
    // Gzip and zlib magic headers.
    QCOMPARE(detectLikelyFormat(compressZlibStream("hello", 15 + 16)),
             std::optional<DecoderStepKind>(DecoderStepKind::GzipZlibInflate));
    QCOMPARE(detectLikelyFormat(compressZlibStream("hello world compressed", 15)),
             std::optional<DecoderStepKind>(DecoderStepKind::GzipZlibInflate));
    // UnixTimestamp beats Hex (10 digits are valid hex too).
    QCOMPARE(detectLikelyFormat("1700000000"),
             std::optional<DecoderStepKind>(DecoderStepKind::UnixTimestampFormat));
    QCOMPARE(detectLikelyFormat("1700000000123"),
             std::optional<DecoderStepKind>(DecoderStepKind::UnixTimestampFormat));
    // Hex beats Base64.
    QCOMPARE(detectLikelyFormat("48656c6c6f"),
             std::optional<DecoderStepKind>(DecoderStepKind::HexToUtf8));
    QCOMPARE(detectLikelyFormat("0xde:ad:be:ef"),
             std::optional<DecoderStepKind>(DecoderStepKind::HexToUtf8));
    // Base64.
    QCOMPARE(detectLikelyFormat("SGVsbG8gV29ybGQ="),
             std::optional<DecoderStepKind>(DecoderStepKind::Base64Decode));
    // URL.
    QCOMPARE(detectLikelyFormat("foo=hello%20world&bar=1"),
             std::optional<DecoderStepKind>(DecoderStepKind::UrlDecode));
    // HTML entities.
    QCOMPARE(detectLikelyFormat("a &amp; b &lt; c"),
             std::optional<DecoderStepKind>(DecoderStepKind::HtmlEntityDecode));
}

void TestArchiveAndScratchpadLimits::sha256NistVectorsAndPrefixClamp() {
    // NIST FIPS 180-4 standard test vectors.
    QCOMPARE(sha256Hex(""),
             std::string("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"));
    QCOMPARE(sha256Hex("abc"),
             std::string("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"));
    QCOMPARE(sha256Hex("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq"),
             std::string("248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"));

    // 1,000,000 repetitions of 'a' via streaming updates across block boundaries.
    Sha256 hasher;
    const std::string chunk(1000U, 'a');
    for (int i = 0; i < 1000; ++i) {
        hasher.update(chunk);
    }
    QCOMPARE(hasher.finalizeHex(),
             std::string("cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0"));

    // Prefix length clamping to [1, 64].
    QCOMPARE(sha256HexPrefix("abc", 0U), std::string("b"));
    QCOMPARE(sha256HexPrefix("abc"), std::string("ba7816bf8f01cfea"));
    QCOMPARE(sha256HexPrefix("abc", 64U), sha256Hex("abc"));
    QCOMPARE(sha256HexPrefix("abc", 200U), sha256Hex("abc"));
}

void TestArchiveAndScratchpadLimits::highlighterValidationCapsAndPrecedence() {
    // Color validation.
    auto emptyCol = HighlighterEngine::parseHexColor("");
    QVERIFY(isOk(emptyCol));
    QCOMPARE(std::get<std::uint32_t>(emptyCol), std::uint32_t{0});

    auto validCol = HighlighterEngine::parseHexColor("#12aBcD");
    QVERIFY(isOk(validCol));
    QCOMPARE(std::get<std::uint32_t>(validCol), std::uint32_t{0xFF12ABCDU});

    QVERIFY(!isOk(HighlighterEngine::parseHexColor("123456")));
    QVERIFY(!isOk(HighlighterEngine::parseHexColor("#12345")));
    QVERIFY(!isOk(HighlighterEngine::parseHexColor("#1234567")));
    QVERIFY(!isOk(HighlighterEngine::parseHexColor("#GGGGGG")));

    // Pattern validation and 512 B cap.
    QVERIFY(!isOk(HighlighterEngine::validatePattern("", false)));
    QVERIFY(isOk(HighlighterEngine::validatePattern(std::string(512U, 'x'), false)));
    QCOMPARE(getError(HighlighterEngine::validatePattern(std::string(513U, 'x'), false)).code,
             ErrorCode::InvalidInput);
    QCOMPARE(getError(HighlighterEngine::validatePattern("[unclosed", true)).code,
             ErrorCode::InvalidRegex);
    QVERIFY(isOk(HighlighterEngine::validatePattern("[unclosed", false)));
    QCOMPARE(getError(HighlighterEngine::validatePattern("a\\nb", true)).code,
             ErrorCode::InvalidRegex);

    // 16-rule/set and 16-set caps + duplicate ID rejection.
    HighlighterRuleSet overRules{"s1", "Too many rules", {}};
    for (int i = 0; i < 17; ++i) {
        std::string ruleId = "r";
        ruleId += std::to_string(i);
        overRules.rules.push_back(HighlighterRule{std::move(ruleId), true, "ERR", false, true,
                                                  HighlighterScope::MatchSpan, "#FF0000", ""});
    }
    QCOMPARE(getError(HighlighterEngine::validateRuleSet(overRules)).code, ErrorCode::InvalidInput);
    QCOMPARE(getError(HighlighterEngine::compile(overRules)).code, ErrorCode::InvalidInput);

    HighlighterRuleSet dupRuleId{"s1", "Dup IDs", {}};
    dupRuleId.rules.push_back(
        HighlighterRule{"dup", true, "A", false, true, HighlighterScope::MatchSpan, "#112233", ""});
    dupRuleId.rules.push_back(
        HighlighterRule{"dup", true, "B", false, true, HighlighterScope::MatchSpan, "#445566", ""});
    QCOMPARE(getError(HighlighterEngine::validateRuleSet(dupRuleId)).code, ErrorCode::InvalidInput);

    std::vector<HighlighterRuleSet> overSets;
    for (int i = 0; i < 17; ++i) {
        std::string setId = "set-";
        setId += std::to_string(i);
        overSets.push_back(HighlighterRuleSet{std::move(setId), "Set", {}});
    }
    QCOMPARE(getError(HighlighterEngine::validateRuleSets(overSets)).code, ErrorCode::InvalidInput);

    // Precedence: first matching enabled WholeLine wins; MatchSpan applies top-to-bottom last-wins.
    HighlighterRuleSet set;
    set.id = "prec";
    set.name = "Precedence";
    set.rules = {
        HighlighterRule{"disabled-wl", false, "ERROR", false, true, HighlighterScope::WholeLine,
                        "#010101", "#020202"},
        HighlighterRule{"wl1", true, "ERROR", false, true, HighlighterScope::WholeLine, "#AA0000",
                        "#110000"},
        HighlighterRule{"wl2", true, "timeout", false, false, HighlighterScope::WholeLine,
                        "#00AA00", "#001100"},
        HighlighterRule{"ms1", true, "ERROR.*timeout", true, false, HighlighterScope::MatchSpan,
                        "#FF0000", ""},
        HighlighterRule{"ms2", true, "timeout", false, false, HighlighterScope::MatchSpan, "",
                        "#00FF00"},
        HighlighterRule{"ms3", true, "OUT", false, false, HighlighterScope::MatchSpan, "#0000FF",
                        "#FFFF00"},
    };

    auto compiled = HighlighterEngine::compile(set);
    QVERIFY(isOk(compiled));
    const auto& engine = std::get<HighlighterEngine>(compiled);
    QCOMPARE(engine.compiledRuleCount(), std::size_t{5});
    QCOMPARE(engine.ruleSetId(), std::string("prec"));
    QCOMPARE(engine.ruleSetName(), std::string("Precedence"));

    // Subject: "xx ERROR: timeout yy\r\n" -> stripped to "xx ERROR: timeout yy" (len 20).
    // "ERROR: timeout" = [3, 17): ms1 sets fg=#FF0000
    // "timeout"        = [10, 17): ms2 sets bg=#00FF00 (inherits fg=#FF0000 from ms1!)
    // "out"            = [14, 17): ms3 sets fg=#0000FF, bg=#FFFF00 (last wins!)
    const LineHighlightResult res = engine.evaluateLine("xx ERROR: timeout yy\r\n");
    QVERIFY(!res.limitExceeded);
    QCOMPARE(res.baseFgRgba, std::optional<std::uint32_t>(0xFFAA0000U));
    QCOMPARE(res.baseBgRgba, std::optional<std::uint32_t>(0xFF110000U));
    QCOMPARE(res.spans.size(), std::size_t{3});

    QCOMPARE(res.spans[0].startByte, std::uint32_t{3});
    QCOMPARE(res.spans[0].lengthBytes, std::uint32_t{7}); // [3, 10) "ERROR: "
    QCOMPARE(res.spans[0].fgRgba, std::uint32_t{0xFFFF0000U});
    QCOMPARE(res.spans[0].bgRgba, std::uint32_t{0x00000000U});

    QCOMPARE(res.spans[1].startByte, std::uint32_t{10});
    QCOMPARE(res.spans[1].lengthBytes, std::uint32_t{4}); // [10, 14) "time"
    QCOMPARE(res.spans[1].fgRgba, std::uint32_t{0xFFFF0000U});
    QCOMPARE(res.spans[1].bgRgba, std::uint32_t{0xFF00FF00U});

    QCOMPARE(res.spans[2].startByte, std::uint32_t{14});
    QCOMPARE(res.spans[2].lengthBytes, std::uint32_t{3}); // [14, 17) "out"
    QCOMPARE(res.spans[2].fgRgba, std::uint32_t{0xFF0000FFU});
    QCOMPARE(res.spans[2].bgRgba, std::uint32_t{0xFFFFFF00U});
}

void TestArchiveAndScratchpadLimits::highlighterRedosStage2LimitsAndJitFallback() {
    // 1. ReDoS pattern hits Stage 2 match_limit=10000 cleanly without stalling.
    HighlighterRuleSet redosSet;
    redosSet.id = "redos";
    redosSet.name = "ReDoS";
    redosSet.rules = {
        HighlighterRule{"r1", true, "(a+)+b", true, true, HighlighterScope::MatchSpan, "#FF0000",
                        ""},
        HighlighterRule{"r2", true, "(a+)+b", true, true, HighlighterScope::WholeLine, "#00FF00",
                        ""},
    };
    auto compiled = HighlighterEngine::compileShared(redosSet);
    QVERIFY(isOk(compiled));
    const auto engine = std::get<std::shared_ptr<const HighlighterEngine>>(compiled);
    const std::string pathological = std::string(35U, 'a') + "!b";
    const LineHighlightResult res = engine->evaluateLine(pathological);
    QVERIFY(res.limitExceeded);
    QVERIFY(res.spans.empty());
    QVERIFY(!res.baseFgRgba.has_value());

    // 2. JIT-blocked fallback produces identical highlighting results.
    ForceJitGuard guard(true);
    HighlighterRuleSet jitSet;
    jitSet.id = "jit";
    jitSet.name = "JIT Fallback";
    jitSet.rules = {
        HighlighterRule{"err", true, R"(\bERROR\b)", true, true, HighlighterScope::MatchSpan,
                        "#FCA5A5", ""},
    };
    auto interpRes = HighlighterEngine::compile(jitSet);
    QVERIFY(isOk(interpRes));
    const auto& interpEngine = std::get<HighlighterEngine>(interpRes);
    QVERIFY(interpEngine.isJitFallbackActive());
    const LineHighlightResult hit = interpEngine.evaluateLine("[ERROR] failed");
    QVERIFY(!hit.limitExceeded);
    QCOMPARE(hit.spans.size(), std::size_t{1});
    QCOMPARE(hit.spans[0].startByte, std::uint32_t{1});
    QCOMPARE(hit.spans[0].lengthBytes, std::uint32_t{5});
    QCOMPARE(hit.spans[0].fgRgba, std::uint32_t{0xFFFCA5A5U});
}

void TestArchiveAndScratchpadLimits::stagingDirLifecycleOrphansAndEdgeCases() {
    ScopedTempDir tmp;

    // defaultBaseDir() with XDG_CACHE_HOME set, then unset with HOME set.
    {
        const char* origXdg = std::getenv("XDG_CACHE_HOME");
        const std::string savedXdg = (origXdg != nullptr) ? origXdg : "";
        const bool hadXdg = (origXdg != nullptr);

        const char* origHome = std::getenv("HOME");
        const std::string savedHome = (origHome != nullptr) ? origHome : "";
        const bool hadHome = (origHome != nullptr);

        const std::string customXdg = tmp.file("xdg_cache").string();
        QCOMPARE(::setenv("XDG_CACHE_HOME", customXdg.c_str(), 1), 0);
        QCOMPARE(StagingDir::defaultBaseDir(),
                 std::filesystem::path(customXdg) / "qlogg" / "extracted");

        QCOMPARE(::unsetenv("XDG_CACHE_HOME"), 0);
        const std::string customHome = tmp.file("fake_home").string();
        QCOMPARE(::setenv("HOME", customHome.c_str(), 1), 0);
        QCOMPARE(StagingDir::defaultBaseDir(),
                 std::filesystem::path(customHome) / ".cache" / "qlogg" / "extracted");

        QCOMPARE(::unsetenv("HOME"), 0);
        QCOMPARE(StagingDir::defaultBaseDir(),
                 std::filesystem::temp_directory_path() / "qlogg" / "extracted");

        if (hadXdg) {
            QCOMPARE(::setenv("XDG_CACHE_HOME", savedXdg.c_str(), 1), 0);
        }
        if (hadHome) {
            QCOMPARE(::setenv("HOME", savedHome.c_str(), 1), 0);
        }
    }

    // queryFreeSpaceBytes on existing, nested non-existent, and relative paths.
    {
        auto q1 = StagingDir::queryFreeSpaceBytes(tmp.path());
        QVERIFY(isOk(q1));
        QVERIFY(std::get<std::uint64_t>(q1) > 0ULL);

        auto q2 = StagingDir::queryFreeSpaceBytes(tmp.file("a/b/c/nonexistent"));
        QVERIFY(isOk(q2));
        QVERIFY(std::get<std::uint64_t>(q2) > 0ULL);

        auto q3 = StagingDir::queryFreeSpaceBytes(std::filesystem::path("relative_missing"));
        QVERIFY(isOk(q3));
    }

    // generateHexUuid returns 32 lowercase hex chars.
    {
        auto uuidRes = StagingDir::generateHexUuid();
        QVERIFY(isOk(uuidRes));
        QCOMPARE(std::get<std::string>(uuidRes).size(), std::size_t{32});
    }

    // Inactive StagingDir rejects writeMetaJson and finalize.
    {
        StagingDir inactive;
        QCOMPARE(getError(inactive.writeMetaJson("a", "b", 0, false, false)).code,
                 ErrorCode::InvalidInput);
        QCOMPARE(getError(inactive.finalize(0, false, false, {})).code, ErrorCode::InvalidInput);
        inactive.discard();
    }

    // Move construction, move assignment (including overwriting active dir), JSON escaping,
    // and destructor cleanup of active StagingDir.
    const auto baseDir = tmp.file("staging_ops");
    StagingOptions opts = makeStagingOpts(baseDir);
    {
        auto s1Res = StagingDir::create(opts, "a\"b\\c\b\f\n\r\t\x01", "src\x1F/file.log");
        QVERIFY(isOk(s1Res));
        StagingDir s1 = std::get<StagingDir>(std::move(s1Res));
        const std::filesystem::path dir1 = s1.dirPath();
        QVERIFY(s1.lockFd() >= 0);
        QVERIFY(s1.contentFd() >= 0);

        const std::string meta = readFileBytes(dir1 / "meta.json");
        QVERIFY(meta.find("\\\"b\\\\c\\b\\f\\n\\r\\t\\u0001") != std::string::npos);
        QVERIFY(meta.find("src\\u001f/file.log") != std::string::npos);

        // Move construct.
        StagingDir s2(std::move(s1));
        QVERIFY(s1.dirPath().empty());
        QVERIFY(std::filesystem::exists(dir1));

        // Create another active StagingDir and move-assign over s2 (s2's dir1 is discarded).
        auto s3Res = StagingDir::create(opts, "second.log", "/tmp/second.log");
        QVERIFY(isOk(s3Res));
        StagingDir s3 = std::get<StagingDir>(std::move(s3Res));
        const std::filesystem::path dir3 = s3.dirPath();
        s2 = std::move(s3);
        QVERIFY(!std::filesystem::exists(dir1));
        QVERIFY(std::filesystem::exists(dir3));

        // Write final metadata and test finalize().
        QVERIFY(isOk(s2.writeMetaJson("second.log", "/tmp/second.log", 0, true, false)));
        auto handleRes = s2.finalize(0, true, false, {"info"});
        QVERIFY(isOk(handleRes));
        auto handle = std::get<StagedHandle>(std::move(handleRes));
        QVERIFY(handle.isComplete);
        QVERIFY(handle.lockFd.isValid());
        QCOMPARE(handle.warnings.size(), std::size_t{1});
    }

    // Active StagingDir destroyed without finalize() auto-discards its directory.
    std::filesystem::path autoDiscardedPath;
    {
        auto res = StagingDir::create(opts, "auto.log", "/tmp/auto.log");
        QVERIFY(isOk(res));
        autoDiscardedPath = std::get<StagingDir>(res).dirPath();
    }
    QVERIFY(!std::filesystem::exists(autoDiscardedPath));

    // cleanupOrphans() on nonexistent baseDir, stray regular file, fresh .tmp, stale .tmp,
    // unlocked expired dir, and locked active dir.
    {
        auto missingClean = StagingDir::cleanupOrphans(tmp.file("no_such_base"));
        QVERIFY(isOk(missingClean));
        QCOMPARE(std::get<std::size_t>(missingClean), std::size_t{0});

        const auto orphanBase = tmp.file("orphans");
        std::filesystem::create_directories(orphanBase);
        {
            std::ofstream stray(orphanBase / "stray_file.txt");
            stray << "ignore me";
        }
        const auto freshTmp = orphanBase / "1-1-fresh.tmp";
        std::filesystem::create_directories(freshTmp);

        const auto staleTmp = orphanBase / "1-2-stale.tmp";
        std::filesystem::create_directories(staleTmp);
        std::filesystem::last_write_time(staleTmp, std::filesystem::file_time_type::clock::now() -
                                                       std::chrono::hours(2));

        const auto unlockedOrphan = orphanBase / "1-3-unlocked";
        std::filesystem::create_directories(unlockedOrphan);
        {
            std::ofstream lock(unlockedOrphan / ".lock");
            lock << "";
        }

        // Create a locked active dir inside orphanBase.
        StagingOptions orphanOpts = makeStagingOpts(orphanBase);
        auto activeRes = StagingDir::create(orphanOpts, "live.log", "/tmp/live.log");
        QVERIFY(isOk(activeRes));
        auto active = std::get<StagingDir>(std::move(activeRes));
        const std::filesystem::path liveDir = active.dirPath();

        // cleanupOrphans inside create() already ran; verify stray file, freshTmp, and liveDir
        // survived while staleTmp and unlockedOrphan were removed.
        QVERIFY(std::filesystem::exists(orphanBase / "stray_file.txt"));
        QVERIFY(std::filesystem::exists(freshTmp));
        QVERIFY(std::filesystem::exists(liveDir));
        QVERIFY(!std::filesystem::exists(staleTmp));
        QVERIFY(!std::filesystem::exists(unlockedOrphan));
    }

    // evictToQuota() on nonexistent baseDir, stray file + .tmp skipped, and under-quota no-op.
    {
        auto emptyEvict = StagingDir::evictToQuota(100, tmp.file("missing_evict"));
        QVERIFY(isOk(emptyEvict));
        QCOMPARE(std::get<std::uint64_t>(emptyEvict), std::uint64_t{0});

        const auto evBase = tmp.file("evict_base");
        std::filesystem::create_directories(evBase);
        {
            std::ofstream stray(evBase / "file.txt");
            stray << "stray";
        }
        std::filesystem::create_directories(evBase / "skip.tmp");
        const auto d1 = evBase / "old_dir";
        const auto d2 = evBase / "new_dir";
        std::filesystem::create_directories(d1);
        std::filesystem::create_directories(d2);
        {
            std::ofstream c1(d1 / "content.log", std::ios::binary);
            c1 << std::string(1000U, 'A');
            std::ofstream c2(d2 / "content.log", std::ios::binary);
            c2 << std::string(1000U, 'B');
        }
        std::filesystem::last_write_time(d1, std::filesystem::file_time_type::clock::now() -
                                                 std::chrono::hours(2));

        // Under quota -> no eviction.
        auto underRes = StagingDir::evictToQuota(5000U, evBase);
        QVERIFY(isOk(underRes));
        QCOMPARE(std::get<std::uint64_t>(underRes), std::uint64_t{2000});
        QVERIFY(std::filesystem::exists(d1));
        QVERIFY(std::filesystem::exists(d2));

        // Quota forces evicting older d1 while keeping newer d2 and skip.tmp.
        auto overRes = StagingDir::evictToQuota(1000U, evBase);
        QVERIFY(isOk(overRes));
        QCOMPARE(std::get<std::uint64_t>(overRes), std::uint64_t{1000});
        QVERIFY(!std::filesystem::exists(d1));
        QVERIFY(std::filesystem::exists(d2));
        QVERIFY(std::filesystem::exists(evBase / "skip.tmp"));
    }

    // create() fails cleanly when statVfsFn returns error, or baseDir cannot be created.
    {
        StagingOptions errOpts = makeStagingOpts(tmp.file("stat_err"));
        errOpts.statVfsFn = [](const std::filesystem::path&) -> Result<std::uint64_t> {
            return makeError(ErrorCode::IoError, "statvfs boom");
        };
        auto res = StagingDir::create(errOpts, "a.log", "/tmp/a.log");
        QVERIFY(!isOk(res));
        QCOMPARE(getError(res).code, ErrorCode::IoError);

        const auto blocker = tmp.file("not_a_dir");
        {
            std::ofstream ofs(blocker);
            ofs << "block";
        }
        StagingOptions badBase = makeStagingOpts(blocker / "child");
        auto badRes = StagingDir::create(badBase, "a.log", "/tmp/a.log");
        QVERIFY(!isOk(badRes));
        QCOMPARE(getError(badRes).code, ErrorCode::IoError);
    }
}

void TestArchiveAndScratchpadLimits::archiveExtractorRemainingBranches() {
    ScopedTempDir tmp;
    StagingOptions opts = makeStagingOpts(tmp.file("staging"));

    // Pre-cancelled stop token.
    {
        std::stop_source stop;
        stop.request_stop();
        auto res = ArchiveExtractor::extract(tmp.file("any.gz"), opts, {}, stop.get_token());
        QVERIFY(!isOk(res));
        QCOMPARE(getError(res).code, ErrorCode::Cancelled);
    }

    // Unsafe paths: backslash prefix and Windows drive prefix.
    {
        const auto bsTar = tmp.file("backslash.tar");
        QVERIFY(writeTarFile(bsTar, {TarEntrySpec{"\\escape.log", "x\n", AE_IFREG, ""}}));
        QCOMPARE(getError(ArchiveExtractor::extract(bsTar, opts, {}, {}, {})).code,
                 ErrorCode::InvalidInput);

        const auto driveTar = tmp.file("drive.tar");
        QVERIFY(writeTarFile(driveTar, {TarEntrySpec{"C:\\escape.log", "x\n", AE_IFREG, ""}}));
        QCOMPARE(getError(ArchiveExtractor::extract(driveTar, opts, {}, {}, {})).code,
                 ErrorCode::InvalidInput);

        const auto dotTar = tmp.file("dot_only.tar");
        QVERIFY(writeTarFile(dotTar, {TarEntrySpec{"logs/sub/ok.log", "ok\n", AE_IFREG, ""}}));
        auto okRes = ArchiveExtractor::extract(dotTar, opts, {}, {}, {});
        QVERIFY(isOk(okRes));
        QCOMPARE(readFileBytes(std::get<StagedHandle>(okRes).contentPath), std::string("ok\n"));
    }

    // Multi-entry tar with trailing directory only (no extra regular file -> no banner).
    {
        const auto tarTrailingDir = tmp.file("trailing_dir.tar");
        QVERIFY(writeTarFile(tarTrailingDir, {
                                                 TarEntrySpec{"main.log", "only\n", AE_IFREG, ""},
                                                 TarEntrySpec{"empty_dir/", "", AE_IFDIR, ""},
                                             }));
        auto res = ArchiveExtractor::extract(tarTrailingDir, opts, {}, {}, {});
        QVERIFY(isOk(res));
        QVERIFY(std::get<StagedHandle>(res).warnings.empty());
    }

    // Empty .gz payload (0 bytes decompressed) has no regular file entries (format_empty is not
    // enabled) so extraction rejects it cleanly without leaving a staging directory.
    {
        const auto emptyGz = tmp.file("empty.log.gz");
        const std::string emptyCompressed = compressZlibStream("", 15 + 16);
        {
            std::ofstream ofs(emptyGz, std::ios::binary | std::ios::trunc);
            ofs.write(emptyCompressed.data(), static_cast<std::streamsize>(emptyCompressed.size()));
        }
        auto res = ArchiveExtractor::extract(emptyGz, opts, {}, {}, {});
        QVERIFY(!isOk(res));
        const ErrorCode code = getError(res).code;
        QVERIFY(code == ErrorCode::UnsupportedFormat || code == ErrorCode::ArchiveCorrupt);
    }

    // Permission-denied archive when not root.
    if (::geteuid() != 0) {
        const auto noPerm = tmp.file("secret.log.gz");
        QVERIFY(writeRawFilteredStream(noPerm, "hidden\n", ARCHIVE_FILTER_GZIP));
        QCOMPARE(::chmod(noPerm.c_str(), 0000), 0);
        auto res = ArchiveExtractor::extract(noPerm, opts, {}, {}, {});
        QCOMPARE(::chmod(noPerm.c_str(), 0600), 0);
        QVERIFY(!isOk(res));
        QCOMPARE(getError(res).code, ErrorCode::PermissionDenied);
    }

    // Notice severity and isSupportedArchivePath for .lzma / .zstd / uppercase.
    QVERIFY(ArchiveExtractor::isSupportedArchivePath("/tmp/a.log.lzma"));
    QVERIFY(ArchiveExtractor::isSupportedArchivePath("/tmp/a.log.zstd"));
    QVERIFY(ArchiveExtractor::isSupportedArchivePath("/tmp/a.TAR.XZ"));
    QVERIFY(ArchiveExtractor::isSupportedArchivePath("/tmp/a.tbz"));
}

void TestArchiveAndScratchpadLimits::highlighterRemainingBranches() {
    // Empty/default HighlighterEngine evaluation and accessors.
    {
        HighlighterEngine empty;
        QVERIFY(!empty.isJitFallbackActive());
        QVERIFY(empty.ruleSetId().empty());
        QVERIFY(empty.ruleSetName().empty());
        QCOMPARE(empty.compiledRuleCount(), std::size_t{0});
        const LineHighlightResult res = empty.evaluateLine("anything");
        QVERIFY(res.spans.empty());
        QVERIFY(!res.baseFgRgba.has_value());
        QVERIFY(!res.limitExceeded);
    }

    // Move construction and move assignment.
    {
        HighlighterRuleSet set{"mv", "Move", {}};
        set.rules.push_back(HighlighterRule{"r1", true, "OK", false, true,
                                            HighlighterScope::MatchSpan, "#00FF00", ""});
        auto cRes = HighlighterEngine::compile(set);
        QVERIFY(isOk(cRes));
        HighlighterEngine moved(std::get<HighlighterEngine>(std::move(cRes)));
        HighlighterEngine assigned;
        assigned = std::move(moved);
        QCOMPARE(assigned.ruleSetId(), std::string("mv"));
        QCOMPARE(assigned.compiledRuleCount(), std::size_t{1});
    }

    // validateRule rejects invalid fg/bg colors; validateRuleSets rejects duplicate set IDs
    // and invalid inner set; compile rejects invalid enabled rule and skips invalid disabled rule.
    {
        HighlighterRule badFg{"r1",  true, "OK", false, true, HighlighterScope::MatchSpan,
                              "bad", ""};
        QCOMPARE(getError(HighlighterEngine::validateRule(badFg)).code, ErrorCode::InvalidInput);
        HighlighterRule badBg{"r2", true,     "OK", false, true, HighlighterScope::MatchSpan,
                              "",   "#12345Z"};
        QCOMPARE(getError(HighlighterEngine::validateRule(badBg)).code, ErrorCode::InvalidInput);

        HighlighterRuleSet badSet{"bs", "Bad", {badFg}};
        QCOMPARE(getError(HighlighterEngine::validateRuleSet(badSet)).code,
                 ErrorCode::InvalidInput);
        QCOMPARE(getError(HighlighterEngine::compile(badSet)).code, ErrorCode::InvalidInput);
        QCOMPARE(getError(HighlighterEngine::compileShared(badSet)).code, ErrorCode::InvalidInput);

        std::vector<HighlighterRuleSet> dupSets = {
            HighlighterRuleSet{"same", "A", {}},
            HighlighterRuleSet{"same", "B", {}},
        };
        QCOMPARE(getError(HighlighterEngine::validateRuleSets(dupSets)).code,
                 ErrorCode::InvalidInput);

        std::vector<HighlighterRuleSet> badInner = {badSet};
        QCOMPARE(getError(HighlighterEngine::validateRuleSets(badInner)).code,
                 ErrorCode::InvalidInput);

        HighlighterRuleSet disabledBad{"db", "DisabledBad", {badFg}};
        disabledBad.rules[0].enabled = false;
        auto okCompiled = HighlighterEngine::compile(disabledBad);
        QVERIFY(isOk(okCompiled));
        QCOMPARE(std::get<HighlighterEngine>(okCompiled).compiledRuleCount(), std::size_t{0});
    }

    // Zero-length regex match advancement over ASCII + multi-byte UTF-8, empty line,
    // and adjacent same-style span coalescing.
    {
        HighlighterRuleSet set{"adv", "Advance", {}};
        set.rules = {
            HighlighterRule{"zero", true, "", true, true, HighlighterScope::MatchSpan, "#112233",
                            ""},
        };
        // Empty pattern is rejected by validateRule.
        QVERIFY(!isOk(HighlighterEngine::compile(set)));

        set.rules = {
            HighlighterRule{"zmatch", true, "a*", true, true, HighlighterScope::MatchSpan,
                            "#112233", ""},
            HighlighterRule{"euro", true, "\xE2\x82\xAC", false, true, HighlighterScope::MatchSpan,
                            "#445566", "#778899"},
        };
        auto cRes = HighlighterEngine::compile(set);
        QVERIFY(isOk(cRes));
        const auto& engine = std::get<HighlighterEngine>(cRes);

        const LineHighlightResult emptyRes = engine.evaluateLine("");
        QVERIFY(emptyRes.spans.empty());

        const LineHighlightResult multiRes = engine.evaluateLine("aa\xE2\x82\xAC\xE2\x82\xACx\n");
        QVERIFY(!multiRes.spans.empty());
        // Coalesced euro span covers bytes [2, 8).
        bool foundCoalesced = false;
        for (const auto& sp : multiRes.spans) {
            if (sp.startByte == 2U && sp.lengthBytes == 6U && sp.fgRgba == 0xFF445566U) {
                foundCoalesced = true;
            }
        }
        QVERIFY(foundCoalesced);
    }
}

void TestArchiveAndScratchpadLimits::scratchpadRemainingBranches() {
    // decoderStepName across all enum values.
    const std::array<DecoderStepKind, 9> allKinds = {{
        DecoderStepKind::JsonFormat,
        DecoderStepKind::XmlFormat,
        DecoderStepKind::Base64Decode,
        DecoderStepKind::UrlDecode,
        DecoderStepKind::HexToUtf8,
        DecoderStepKind::JwtSplit,
        DecoderStepKind::HtmlEntityDecode,
        DecoderStepKind::UnixTimestampFormat,
        DecoderStepKind::GzipZlibInflate,
    }};
    for (DecoderStepKind kind : allKinds) {
        QVERIFY(!decoderStepName(kind).empty());
    }

    // Empty gzip input error.
    QCOMPARE(getError(applyTransform(DecoderStepKind::GzipZlibInflate, "")).code,
             ErrorCode::DecodeError);

    // JWT invalid header base64, invalid payload base64, non-base64url chars, empty payload.
    QCOMPARE(getError(applyTransform(DecoderStepKind::JwtSplit, "A.eyJzdWIiOjF9")).code,
             ErrorCode::DecodeError);
    QCOMPARE(getError(applyTransform(DecoderStepKind::JwtSplit, "eyJhIjoxfQ.A")).code,
             ErrorCode::DecodeError);
    QCOMPARE(getError(applyTransform(DecoderStepKind::JwtSplit, "eyJhIjoxfQ.")).code,
             ErrorCode::DecodeError);
    QCOMPARE(getError(applyTransform(DecoderStepKind::JwtSplit, "eyJhIjoxfQ.bad$char")).code,
             ErrorCode::DecodeError);

    // Base64 invalid padding length (valid remainder 2 with only 1 '=', remainder 0 with '=').
    QCOMPARE(getError(applyTransform(DecoderStepKind::Base64Decode, "SGVsbG8===")).code,
             ErrorCode::DecodeError);
    QCOMPARE(getError(applyTransform(DecoderStepKind::Base64Decode, "AB=")).code,
             ErrorCode::DecodeError);

    // HTML entities: empty numeric, hex overflow (>8 digits), bad hex digit, dec overflow (>10),
    // bad dec digit, 2-byte and 3-byte UTF-8 numeric entities, missing semicolon.
    {
        const std::string input = "&#;&#x123456789;&#xZZ;&#12345678901;&#12a;&#xE9;&#x20AC;&amp";
        auto res = applyTransform(DecoderStepKind::HtmlEntityDecode, input);
        QVERIFY(isOk(res));
        const std::string expected =
            "&#;&#x123456789;&#xZZ;&#12345678901;&#12a;\xC3\xA9\xE2\x82\xAC&amp";
        QCOMPARE(std::get<std::string>(res), expected);
    }

    // UnixTimestampFormat: 16/19/invalid lengths and empty.
    QCOMPARE(getError(applyTransform(DecoderStepKind::UnixTimestampFormat, "")).code,
             ErrorCode::DecodeError);
    QCOMPARE(getError(applyTransform(DecoderStepKind::UnixTimestampFormat, "123456789012")).code,
             ErrorCode::DecodeError);

    // detectLikelyFormat negative/edge cases for zlib-looking printable text, odd hex,
    // short/invalid base64, invalid percent escape, and non-entity ampersand.
    QCOMPARE(detectLikelyFormat("x"), std::nullopt);
    QCOMPARE(detectLikelyFormat("x^2 + y"), std::nullopt);
    QCOMPARE(detectLikelyFormat("0x12:3"), std::nullopt);
    QCOMPARE(detectLikelyFormat("ABC"), std::nullopt);
    QCOMPARE(detectLikelyFormat("A===="), std::nullopt);
    QCOMPARE(detectLikelyFormat("SGVsbG8"), std::nullopt); // 7 chars, no padding
    QCOMPARE(detectLikelyFormat("SGVsb"), std::nullopt);   // remainder 1
    QCOMPARE(detectLikelyFormat("a%2g"), std::nullopt);
    QCOMPARE(detectLikelyFormat("a & b"), std::nullopt);
    QCOMPARE(detectLikelyFormat("a &unknown; b"), std::nullopt);
    QCOMPARE(detectLikelyFormat("a &#65; b"),
             std::optional<DecoderStepKind>(DecoderStepKind::HtmlEntityDecode));
    QCOMPARE(detectLikelyFormat("[1, 2, 3]"),
             std::optional<DecoderStepKind>(DecoderStepKind::JsonFormat));
    QCOMPARE(detectLikelyFormat("<!-- comment -->"),
             std::optional<DecoderStepKind>(DecoderStepKind::XmlFormat));
    QCOMPARE(detectLikelyFormat("<?xml version=\"1.0\"?>"),
             std::optional<DecoderStepKind>(DecoderStepKind::XmlFormat));
    QCOMPARE(detectLikelyFormat("<_tag/>"),
             std::optional<DecoderStepKind>(DecoderStepKind::XmlFormat));

    // Pre-cancelled stop token on Url, Hex, Html, Base64 (>4 KiB stride).
    {
        std::stop_source stop;
        stop.request_stop();
        QCOMPARE(
            getError(applyTransform(DecoderStepKind::UrlDecode, "a%20b", stop.get_token())).code,
            ErrorCode::Cancelled);
        QCOMPARE(
            getError(applyTransform(DecoderStepKind::HexToUtf8, "4142", stop.get_token())).code,
            ErrorCode::Cancelled);
        QCOMPARE(
            getError(applyTransform(DecoderStepKind::HtmlEntityDecode, "&amp;", stop.get_token()))
                .code,
            ErrorCode::Cancelled);
    }
}

QTEST_MAIN(TestArchiveAndScratchpadLimits)
#include "tst_archive_and_scratchpad_limits.moc"
