#include "core/cmm_log_export.h"
#include <miniz.h>

#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#define PACKAGE_CHECK(x) do { if (!(x)) { std::fprintf(stderr, "Support package check failed at %d: %s\n", __LINE__, #x); return 1; } } while (false)

int TestSupportPackage() {
    namespace fs = std::filesystem;
    const auto dir = fs::temp_directory_path() /
        (L"CrimsonSupportTest-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    PACKAGE_CHECK(fs::create_directory(dir));
    struct Cleanup {
        fs::path path;
        ~Cleanup() { std::error_code error; fs::remove_all(path, error); }
    } cleanup{dir};
    const auto root = dir / L"CrimsonModMenu";
    const auto zip = dir / L"support.zip";
    fs::create_directories(root / L"mod");
    std::ofstream(root / L"mod" / L"snapshot.dmp.tmp") << "pending";
    std::ofstream(dir / L"outside.ini") << "outside";
    PACKAGE_CHECK(cmm::WriteLogArchive(root, zip) == cmm::LogExportResult::Empty && !fs::exists(zip));
    struct Entry { const char* name; std::string contents; };
    const Entry expected[] = {
        {"settings.ini", "host"}, {"mod/settings.ini", "mod"}, {"mod/session.LoG", "log"},
        {"mod/history.LOGS", ""}, {"mod/卡顿.DmP", std::string("MDMP\0\xff", 6)}
    };
    for (const auto& entry : expected) {
        std::ofstream out(root / fs::u8path(entry.name), std::ios::binary);
        out.write(entry.contents.data(), entry.contents.size());
        PACKAGE_CHECK(out.good());
    }
    PACKAGE_CHECK(cmm::WriteLogArchive(root, zip) == cmm::LogExportResult::Saved);
    std::ifstream input(zip, std::ios::binary);
    std::vector<char> bytes{std::istreambuf_iterator<char>(input), {}};
    mz_zip_archive reader{};
    PACKAGE_CHECK(mz_zip_reader_init_mem(&reader, bytes.data(), bytes.size(), 0));
    struct EndReader {
        mz_zip_archive& archive;
        ~EndReader() { mz_zip_reader_end(&archive); }
    } endReader{reader};
    PACKAGE_CHECK(mz_zip_reader_get_num_files(&reader) == std::size(expected));
    for (const auto& entry : expected) {
        const auto index = mz_zip_reader_locate_file(&reader, entry.name, nullptr, MZ_ZIP_FLAG_CASE_SENSITIVE);
        PACKAGE_CHECK(index >= 0);
        mz_zip_archive_file_stat stat{};
        PACKAGE_CHECK(mz_zip_reader_file_stat(&reader, index, &stat) && stat.m_uncomp_size == entry.contents.size());
        std::string unpacked(entry.contents.size(), '\0');
        PACKAGE_CHECK(mz_zip_reader_extract_to_mem(&reader, index, unpacked.data(), unpacked.size(), 0));
        PACKAGE_CHECK(unpacked == entry.contents);
    }
    std::puts("[PASS] TestSupportPackage");
    return 0;
}
