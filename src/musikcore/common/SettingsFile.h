#pragma once

#include <musikcore/abi.h>
#include "Filesystem.h"
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <stdexcept>
#ifdef _WIN32
#include <share.h>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace musik { namespace core { namespace settings_file {
    namespace fs = std::filesystem;

    inline fs::path Directory(const std::string& base) {
        using musik::core::sdk::fs::pathFromUtf8;
#ifdef _WIN32
        const auto* directory = _wgetenv(L"MUSIKCUBE_GUI_CONFIG");
#else
        const auto* directory = std::getenv("MUSIKCUBE_GUI_CONFIG");
#endif
        if (directory && *directory) {
            return fs::path(directory);
        }
        if (base.empty()) {
            throw std::runtime_error("missing settings directory");
        }
        return pathFromUtf8(base);
    }

#ifdef _WIN32
    using FileHandle = std::unique_ptr<void, decltype(&CloseHandle)>;

    inline std::string Read(const fs::path& file) {
        /* replacement needs delete sharing, even when the old file is only open for reading. */
        const auto handle = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            throw std::runtime_error("cannot open settings");
        }
        const FileHandle input(handle, CloseHandle);
        LARGE_INTEGER size {};
        if (!GetFileSizeEx(handle, &size) || size.QuadPart > MAXDWORD) {
            throw std::runtime_error("cannot determine settings file size");
        }
        std::string text(static_cast<size_t>(size.QuadPart), '\0');
        DWORD count = 0;
        if (!ReadFile(handle, text.data(), static_cast<DWORD>(text.size()), &count, nullptr) || count != text.size()) {
            throw std::runtime_error("cannot read settings");
        }
        return text;
    }

    inline bool replaceSharedFile(const fs::path& temp, const fs::path& file) {
#if NTDDI_VERSION >= NTDDI_WIN10_RS1
        /* POSIX rename lets existing readers finish on the old file while new readers open the replacement. */
        const auto handle = CreateFileW(temp.c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            return false;
        }
        const FileHandle source(handle, CloseHandle);
        const auto path = fs::absolute(file);
        const auto length = path.native().size() * sizeof(wchar_t);
        std::vector<char> buffer(sizeof(FILE_RENAME_INFO) + length);
        auto* info = reinterpret_cast<FILE_RENAME_INFO*>(buffer.data());
        info->Flags = FILE_RENAME_FLAG_REPLACE_IF_EXISTS | FILE_RENAME_FLAG_POSIX_SEMANTICS;
        info->FileNameLength = static_cast<DWORD>(length);
        std::memcpy(info->FileName, path.c_str(), length);
        return SetFileInformationByHandle(handle, FileRenameInfoEx, info, static_cast<DWORD>(buffer.size())) != 0;
#else
        return MoveFileExW(temp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
#endif
    }
#else
    inline std::string Read(const fs::path& file) {
        std::ifstream input(file, std::ios::binary);
        if (!input) {
            throw std::runtime_error("cannot open settings");
        }
        input.exceptions(std::ios::badbit);
        return { std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>() };
    }
#endif

    using Lock = std::unique_ptr<FILE, decltype(&fclose)>;

    inline Lock LockWriter(fs::path file) {
        fs::create_directories(file.parent_path());
        file += ".lock";
#ifdef _WIN32
        Lock lock(_wfsopen(file.c_str(), L"ab", _SH_DENYRW), fclose);
#else
        Lock lock(fopen(file.c_str(), "a"), fclose);
        if (lock && flock(fileno(lock.get()), LOCK_EX | LOCK_NB) != 0) {
            lock.reset();
        }
#endif
        return lock;
    }

    /* the caller holds the writer lock through the entire read, update and replacement. */
    inline mc_result Replace(const fs::path& file, const std::string& text) {
        auto temp = file;
        temp += ".tmp";
        /* the writer lock also covers cleanup after an interrupted write. */
        fs::remove(temp);
#ifdef _WIN32
        auto* output = _wfopen(temp.c_str(), L"wbx");
#else
        const int fd = open(temp.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
        auto* output = fd < 0 ? nullptr : fdopen(fd, "wb");
        if (!output && fd >= 0) {
            close(fd);
        }
#endif
        if (!output) {
            return MC_ERROR_IO;
        }
        const bool written = fwrite(text.data(), 1, text.size(), output) == text.size();
        std::error_code error;
        if (!fclose(output) && written) {
#ifdef _WIN32
            if (replaceSharedFile(temp, file)) {
                return MC_OK;
            }
#else
            fs::rename(temp, file, error);
            if (!error) {
                return MC_OK;
            }
#endif
        }
        fs::remove(temp, error);
        return MC_ERROR_IO;
    }
} } }
