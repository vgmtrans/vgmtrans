/**
 * VGMTrans (c) - 2002-2026
 * Licensed under the zlib license
 * See the included LICENSE for more information
 */

#include "DBGVGMRoot.h"

#include "LogManager.h"
#include "VGMFile.h"

#include <iostream>
#include <string>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__APPLE__)
#include <mach-o/dyld.h>
#endif

DBGVGMRoot dbgRoot;

namespace {

// argv[0] is a last resort, as it's just a bare name when the shell is launched through PATH
std::filesystem::path executablePath([[maybe_unused]] const char* argv0) {
#if defined(_WIN32)
  std::wstring path(32768, L'\0');  // The longest path Windows supports
  path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
  return path;
#elif defined(__APPLE__)
  uint32_t size = 0;
  _NSGetExecutablePath(nullptr, &size);
  std::string path(size, '\0');
  _NSGetExecutablePath(path.data(), &size);
  return path.c_str();
#elif defined(__linux__)
  return "/proc/self/exe";  // A symlink, which the caller resolves
#else
  return argv0;
#endif
}

}  // namespace

DBGVGMRoot::DBGVGMRoot() {
}

bool DBGVGMRoot::init() {
  return VGMRoot::init();
}

void DBGVGMRoot::UI_setRootPtr(VGMRoot** theRoot) {
  *theRoot = &dbgRoot;
}

void DBGVGMRoot::UI_log(LogItem* theLog) {
  // Simple stdout logging for now, maybe filtered
  if (theLog->logLevel() <= LOG_LEVEL_WARN) {
    std::cout << "[" << theLog->source() << "] " << theLog->text() << std::endl;
  }
}

void DBGVGMRoot::locateExecutable(const char* argv0) {
  std::error_code ec;
  m_executableDir = std::filesystem::weakly_canonical(executablePath(argv0), ec).parent_path();
}

std::filesystem::path DBGVGMRoot::UI_getResourceDirPath() {
  std::error_code ec;
  if (std::filesystem::exists(m_executableDir / "mame_roms.json", ec)) {
    return m_executableDir;
  }
  return VGMRoot::UI_getResourceDirPath();
}

std::filesystem::path DBGVGMRoot::UI_getSaveFilePath(const std::string& suggestedFilename,
                                                     const std::string& extension) {
  // For debug tool, mainly specialized dumps.
  // If needed, can prompt user or use current dir.
  return std::filesystem::path(suggestedFilename).replace_extension(extension);
}

std::filesystem::path DBGVGMRoot::UI_getSaveDirPath(const std::filesystem::path& suggestedDir) {
  return std::filesystem::current_path();
}

std::vector<VGMFile*> DBGVGMRoot::getLoadedFiles() {
  std::vector<VGMFile*> files;
  for (auto& variant : vgmFiles()) {
    VGMFile* file = variantToVGMFile(variant);
    if (file) {
      files.push_back(file);
    }
  }
  return files;
}
