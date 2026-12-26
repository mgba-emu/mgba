/*
 * Copyright (C) 2026 Ishan
 * Android Port component of mGBA.
 *
 * This program is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 3.
 *
 * This program is distributed without any warranty. See the GNU General Public License for more details.
 */

#include "zip_utils.h"
#include "../log/log.h"
#include "minizip/unzip.h"
#include <minizip/zip.h>
#include <minizip/ioapi.h>
#include <zlib.h>
#include <filesystem>
#include <fstream>
#include <vector>
#include <charconv>
#include <string>
#include <iostream>
#include <unistd.h>
#include <fcntl.h>
#include <sys/types.h>
#include <cstdint>
#include <sstream>

namespace fs = std::filesystem;

namespace {
    struct FdStream {
        int fd;
    };

    voidpf ZCALLBACK fd_open_file_func(voidpf opaque, const char * /*filename*/, int /*mode*/) {
        int orig_fd = static_cast<int>(reinterpret_cast<intptr_t>(opaque));

        int dup_fd = dup(orig_fd);
        if (dup_fd < 0) return nullptr;

        lseek(dup_fd, 0, SEEK_SET);
        return new FdStream{dup_fd};
    }

    uLong ZCALLBACK fd_read_file_func(voidpf /*opaque*/, voidpf stream, void *buf, uLong size) {
        auto *fds = static_cast<FdStream *>(stream);
        ssize_t res = read(fds->fd, buf, size);
        return (res < 0) ? 0 : static_cast<uLong>(res);
    }

    uLong ZCALLBACK fd_write_file_func(voidpf /*opaque*/, voidpf stream, const void *buf, uLong size) {
        auto *fds = static_cast<FdStream *>(stream);
        ssize_t res = write(fds->fd, buf, size);
        return (res < 0) ? 0 : static_cast<uLong>(res);
    }

    long ZCALLBACK fd_tell_file_func(voidpf /*opaque*/, voidpf stream) {
        auto *fds = static_cast<FdStream *>(stream);
        return static_cast<long>(lseek(fds->fd, 0, SEEK_CUR));
    }

    long ZCALLBACK fd_seek_file_func(voidpf /*opaque*/, voidpf stream, uLong offset, int origin) {
        auto *fds = static_cast<FdStream *>(stream);
        int optype = SEEK_SET;
        switch (origin) {
            case ZLIB_FILEFUNC_SEEK_CUR:
                optype = SEEK_CUR;
                break;
            case ZLIB_FILEFUNC_SEEK_END:
                optype = SEEK_END;
                break;
            case ZLIB_FILEFUNC_SEEK_SET:
                optype = SEEK_SET;
                break;
            default:
                return -1;
        }
        return (lseek(fds->fd, static_cast<off_t>(offset), optype) < 0) ? -1 : 0;
    }

    int ZCALLBACK fd_close_file_func(voidpf /*opaque*/, voidpf stream) {
        auto *fds = static_cast<FdStream *>(stream);
        if (fds) {
            close(fds->fd);
            delete fds;
        }
        return 0;
    }

    int ZCALLBACK fd_testerror_file_func(voidpf /*opaque*/, voidpf /*stream*/) {
        return 0;
    }

    inline void fill_fd_filefunc(zlib_filefunc_def *pfilefunc, int fd) {
        pfilefunc->zopen_file = fd_open_file_func;
        pfilefunc->zread_file = fd_read_file_func;
        pfilefunc->zwrite_file = fd_write_file_func;
        pfilefunc->ztell_file = fd_tell_file_func;
        pfilefunc->zseek_file = fd_seek_file_func;
        pfilefunc->zclose_file = fd_close_file_func;
        pfilefunc->zerror_file = fd_testerror_file_func;
        pfilefunc->opaque = reinterpret_cast<voidpf>(static_cast<intptr_t>(fd));
    }
} // namespace

namespace ZipUtils {
    constexpr int kManifestVersion = 1;

    bool exportUserData(const std::string &folderPath, int outFd, const std::string &appId) {
        fs::path rootPath(folderPath);
        if (!fs::exists(rootPath) || !fs::is_directory(rootPath)) {
            LOGE("Folder does not exist or is not a directory.");
            return false;
        }

        zlib_filefunc_def filefunc;
        fill_fd_filefunc(&filefunc, outFd);

        zipFile zf = zipOpen2(nullptr, APPEND_STATUS_CREATE, nullptr, &filefunc);
        if (!zf) {
            LOGE("Failed to initialize zip stream on target FD.");
            return false;
        }

        std::string manifestContent = "app_id=" + appId + "\nversion=" + std::to_string(kManifestVersion) + "\n";
        zip_fileinfo manifestInfo{};

        if (zipOpenNewFileInZip(zf, ".app_manifest", &manifestInfo, nullptr, 0, nullptr, 0, nullptr, Z_DEFLATED, Z_DEFAULT_COMPRESSION) == ZIP_OK) {
            zipWriteInFileInZip(zf, manifestContent.c_str(), manifestContent.length());
            zipCloseFileInZip(zf);
        } else {
            zipClose(zf, nullptr);
            return false;
        }

        constexpr size_t BUFFER_SIZE = 16384;
        std::vector<char> buffer(BUFFER_SIZE);

        try {
            for (const auto &entry: fs::recursive_directory_iterator(rootPath)) {
                fs::path relPath = fs::relative(entry.path(), rootPath);
                std::string zipEntryName = relPath.generic_string();

                zip_fileinfo zi{};

                if (entry.is_directory()) {
                    zipEntryName += '/';

                    int err = zipOpenNewFileInZip(
                            zf,
                            zipEntryName.c_str(),
                            &zi,
                            nullptr, 0,
                            nullptr, 0,
                            nullptr,
                            0,
                            Z_NO_COMPRESSION
                    );

                    if (err == ZIP_OK) {
                        zipCloseFileInZip(zf);
                    }
                } else if (entry.is_regular_file()) {
                    int err = zipOpenNewFileInZip(
                            zf,
                            zipEntryName.c_str(),
                            &zi,
                            nullptr, 0,
                            nullptr, 0,
                            nullptr,
                            Z_DEFLATED,
                            Z_DEFAULT_COMPRESSION
                    );

                    if (err != ZIP_OK) {
                        zipClose(zf, nullptr);
                        return false;
                    }

                    std::ifstream inFile(entry.path(), std::ios::binary);
                    if (!inFile.is_open()) {
                        zipCloseFileInZip(zf);
                        zipClose(zf, nullptr);
                        return false;
                    }

                    while (inFile.read(buffer.data(), buffer.size()) || inFile.gcount() > 0) {
                        std::streamsize bytesRead = inFile.gcount();
                        err = zipWriteInFileInZip(zf, buffer.data(), static_cast<unsigned int>(bytesRead));
                        if (err < 0) {
                            inFile.close();
                            zipCloseFileInZip(zf);
                            zipClose(zf, nullptr);
                            return false;
                        }
                    }

                    inFile.close();
                    zipCloseFileInZip(zf);
                }
            }
        } catch (const std::exception &e) {
            LOGE("Exception during compression: {}", e.what());
            zipClose(zf, nullptr);
            return false;
        }

        close(outFd);
        return zipClose(zf, nullptr) == ZIP_OK;
    }

    bool importUserData(int inFd, const std::string &targetExtractDir, const std::string &expectedAppId) {
        zlib_filefunc_def filefunc;
       fill_fd_filefunc(&filefunc, inFd);

        unzFile uz = unzOpen2(nullptr, &filefunc);
        if (!uz) return false;

        if (unzLocateFile(uz, ".app_manifest", 1) != UNZ_OK) {
            LOGE("Invalid backup: Missing manifest.");
            unzClose(uz);
            return false;
        }

        if (unzOpenCurrentFile(uz) == UNZ_OK) {
            char manifestBuf[1024] = {0};
            unzReadCurrentFile(uz, manifestBuf, sizeof(manifestBuf) - 1);
            unzCloseCurrentFile(uz);

            std::string manifestContent(manifestBuf);
            std::istringstream stream(manifestContent);
            std::string line;
            bool validAppId = false;
            bool validVersion = false;

            while (std::getline(stream, line)) {
                int eqPos = line.find('=');
                if (eqPos == std::string::npos) {
                    continue;
                }
                std::string key = line.substr(0, eqPos);
                std::string value = line.substr(eqPos + 1);
                if (key == "app_id") {
                    validAppId = value == expectedAppId;
                } else if (key == "version") {
                    int parsedVersion = 0;
                    auto [ptr, ec] = std::from_chars(value.data(), value.data() + value.size(), parsedVersion);
                    if (ec == std::errc() && ptr == value.data() + value.size()) {
                        validVersion = (parsedVersion == kManifestVersion);
                    }
                }
            }

            if (!validAppId) {
                LOGE("Invalid backup: App ID mismatch.");
                unzClose(uz);
                return false;
            }

            if (!validVersion) {
                LOGE("Invalid backup: manifest version mismatch.");
                unzClose(uz);
                return false;
            }
        } else {
            unzClose(uz);
            return false;
        }

        fs::path baseExtractDir(targetExtractDir);
        fs::create_directories(baseExtractDir);

        constexpr size_t BUFFER_SIZE = 16384;
        std::vector<char> buffer(BUFFER_SIZE);

        unzGoToFirstFile(uz);
        do {
            char filename[256];
            unz_file_info file_info;
            unzGetCurrentFileInfo(uz, &file_info, filename, sizeof(filename), nullptr, 0, nullptr, 0);

            std::string entryName(filename);
            if (entryName == ".app_manifest") continue;

            if (entryName.find("..") != std::string::npos || (!entryName.empty() && entryName[0] == '/')) {
                LOGW("Skipping invalid path: %s", entryName.c_str());
                continue;
            }

            fs::path targetPath = baseExtractDir / entryName;

            if (!entryName.empty() && entryName.back() == '/') {
                fs::create_directories(targetPath);
                continue;
            }

            fs::create_directories(targetPath.parent_path());

            if (unzOpenCurrentFile(uz) == UNZ_OK) {
                std::ofstream outFile(targetPath, std::ios::binary | std::ios::trunc);
                if (outFile.is_open()) {
                    int bytesRead;
                    while ((bytesRead = unzReadCurrentFile(uz, buffer.data(), buffer.size())) > 0) {
                        outFile.write(buffer.data(), bytesRead);
                    }
                    outFile.close();
                }
                unzCloseCurrentFile(uz);
            }

        } while (unzGoToNextFile(uz) == UNZ_OK);

        unzClose(uz);
        close(inFd);
        return true;
    }
}