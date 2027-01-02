/*
 * Copyright (C) 2026 Ishan
 * Android Port component of mGBA.
 *
 * This program is free software: you can redistribute it and/or modify it under the terms of the GNU General Public License as published by the Free Software Foundation, version 3.
 *
 * This program is distributed without any warranty. See the GNU General Public License for more details.
 */

#pragma once

#include <string>

namespace ZipUtils {

    bool exportUserData(const std::string& folderPath, int outFd, const std::string& appId);
    bool importUserData(int inFd, const std::string& targetExtractDir, const std::string& expectedAppId);

} // namespace ZipUtils