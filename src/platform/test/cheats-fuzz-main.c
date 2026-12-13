/* Copyright (c) 2013-2026 Jeffrey Pfau
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#ifdef M_CORE_GB
#include <mgba/internal/gb/cheats.h>
#endif
#ifdef M_CORE_GBA
#include <mgba/internal/gba/cheats.h>
#endif
#include <mgba-util/vfs.h>

int main(int argc, char** argv) {
	if (argc != 4) {
		return 1;
	}

	struct mCheatDevice* device = NULL;
#ifdef M_CORE_GB
	if (strcmp(argv[1], "gb") == 0) {
		device = GBCheatDeviceCreate();
	}
#endif
#ifdef M_CORE_GBA
	if (strcmp(argv[1], "gba") == 0) {
		device = GBACheatDeviceCreate();
	}
#endif
	if (!device) {
		return 1;
	}

#ifdef __AFL_HAVE_MANUAL_CONTROL
	__AFL_INIT();
#endif

	struct VFile* vf = VFileOpen(argv[3], O_RDONLY);
	if (!vf) {
		return 1;
	}

	if (strcmp(argv[2], "cheats") == 0) {
		mCheatParseFile(device, vf);
	} else if (strcmp(argv[2], "cht") == 0) {
		mCheatParseEZFChtFile(device, vf);
	} else if (strcmp(argv[2], "libretro") == 0) {
		mCheatParseLibretroFile(device, vf);
	}

	return 0;
}

