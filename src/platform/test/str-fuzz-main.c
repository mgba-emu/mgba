/* Copyright (c) 2013-2026 Jeffrey Pfau
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#include <mgba-util/string.h>
#include <mgba-util/vfs.h>

int main(int argc, char** argv) {
	if (argc != 3) {
		return 1;
	}
	struct VFile* vf = VFileOpen(argv[2], O_RDONLY);
	if (!vf) {
		return 1;
	}

	size_t lengthIn = vf->size(vf);
	void* textIn = vf->map(vf, lengthIn, MAP_READ);
	if (!textIn) {
		vf->close(vf);
		return 1;
	}

	void* out;
	size_t lengthOut;
	if (strcmp(argv[1], "utf8to16") == 0) {
		uint16_t* u16out = utf8to16(textIn, lengthIn);
		if (!u16out) {
			return 1;
		}
		for (lengthOut = 0; u16out[lengthOut]; lengthOut++);
		out = u16out;
	} else if (strcmp(argv[1], "utf16to8") == 0) {
		out = utf16to8(textIn, lengthIn / 2);
		lengthOut = strlen(out);
	} else if (strcmp(argv[1], "latin1toUtf8") == 0) {
		out = latin1ToUtf8(textIn, lengthIn);
		lengthOut = strlen(out);
	} else if (strcmp(argv[1], "gbkToUtf8") == 0) {
		out = gbkToUtf8(textIn, lengthIn);
		lengthOut = strlen(out);
	} else {
		return 1;
	}

	if (!out) {
		return 1;
	}

	write(1, out, lengthOut);
	free(out);

	return 0;
}

