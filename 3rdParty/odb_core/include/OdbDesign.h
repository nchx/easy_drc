// ============================================================================
// OdbDesign.h — EasyDRC OdbDesign Core SDK 伞头（裁剪版）
//
// 上游原版伞头包含 App/OdbAppBase.h（经 IOdbServerApp -> crow_win.h 依赖 Crow），
// Core SDK 不编译服务端，故提供裁剪伞头：仅暴露解析与模型所需头。
// ============================================================================
#ifndef EASYDRC_THIRDPARTY_ODBDESIGN_H
#define EASYDRC_THIRDPARTY_ODBDESIGN_H

#include "FileModel/Design/FileArchive.h"
#include "FileModel/parse_error.h"
#include "FileModel/invalid_odb_error.h"

#include "ProductModel/Design.h"

#include "App/DesignCache.h"

#endif // EASYDRC_THIRDPARTY_ODBDESIGN_H
