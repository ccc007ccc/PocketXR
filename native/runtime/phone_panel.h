// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <jni.h>
#include <string>
jobject pocketxr_create_panel(JNIEnv *env,jobject context,const std::string &pin,int backend);
// False while Android is creating the requested SurfaceView.
bool pocketxr_update_panel(JNIEnv *env,jobject panel,int mode);
