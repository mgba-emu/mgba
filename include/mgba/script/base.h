/* Copyright (c) 2013-2023 Jeffrey Pfau
 *
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this
 * file, You can obtain one at http://mozilla.org/MPL/2.0/. */
#ifndef M_SCRIPT_BASE_H
#define M_SCRIPT_BASE_H

#include <mgba-util/common.h>

CXX_GUARD_START

#include <mgba/script/macros.h>
#include <mgba-util/geometry.h>
#include <mgba-util/image.h>

mSCRIPT_DECLARE_STRUCT(mImage)
mSCRIPT_DECLARE_STRUCT(mRectangle);
mSCRIPT_DECLARE_STRUCT(mSize);

struct mScriptContext;
void mScriptContextAttachImage(struct mScriptContext* context);
void mScriptContextAttachStdlib(struct mScriptContext* context);
void mScriptContextAttachSocket(struct mScriptContext* context);
void mScriptContextSetDefaultFont(struct mScriptContext* context, const void* buffer, size_t length, float size);

CXX_GUARD_END

#endif
