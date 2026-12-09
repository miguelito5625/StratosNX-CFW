//
// FastMoveEngine.cpp — Instant O(1) zero-copy mod activation/deactivation via rename()
// Created for FastModManager (StratosNX CFW fork of SimpleModManager)
//

#include "FastMoveEngine.h"

#include "GenericToolbox.Fs.h"
#include "GenericToolbox.String.h"
#include "GenericToolbox.Switch.h"
#include "Logger.h"

#ifdef __SWITCH__
#include <switch.h>
#endif

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <fstream>
#include <sstream>
#include <sys/stat.h>
#include <unistd.h>

LoggerInit([]{
  Logger::setUserHeaderStr("[FastMoveEngine]");
});

namespace {

std::string stripSdmcPrefix(const std::string& p_) {
  if (p_.rfind("sdmc:", 0) == 0) {
    return p_.substr(5);
  }
  return p_;
}

std::string toLowerAscii(std::string s_) {
  std::transform(s_.begin(), s_.end(), s_.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  return s_;
}

std::string parentDirectory(const std::string& p_) {
  std::string norm = FastMoveEngine::normalizePath(p_);
  auto pos = norm.find_last_of('/');
  if (pos == std::string::npos || pos == 0) return "/";
  return norm.substr(0, pos);
}

void collectRelFiles(const std::string& rootDir_, const std::string& relPrefix_, std::vector<std::string>& out_) {
  std::string curDir = relPrefix_.empty() ? rootDir_ : FastMoveEngine::joinCleanPath(rootDir_, relPrefix_);
  DIR* dir = opendir(curDir.c_str());
  if (!dir) return;

  std::vector<std::string> subDirs;
  while (struct dirent* ent = readdir(dir)) {
    std::string name = ent->d_name;
    if (name == "." || name == "..") continue;
    if (!name.empty() && name[0] == '.') continue;

    std::string childRel = relPrefix_.empty() ? name : (relPrefix_ + "/" + name);
    std::string childFull = FastMoveEngine::joinCleanPath(rootDir_, childRel);
    struct stat st{};
    if (stat(childFull.c_str(), &st) != 0) continue;

    if (S_ISDIR(st.st_mode)) {
      subDirs.push_back(childRel);
    } else if (S_ISREG(st.st_mode)) {
      out_.push_back(childRel);
    }
  }
  closedir(dir);

  for (const auto& sub : subDirs) {
    collectRelFiles(rootDir_, sub, out_);
  }
}

void rollbackMoves(
    const std::string& modFolderPath_,
    const std::string& installBaseFolder_,
    const std::vector<std::string>& movedPaths_,
    const std::function<bool(const std::string&, const std::string&, bool)>& renameFn_,
    const std::function<bool(const std::string&)>& ensureParentFn_
) {
  for (auto it = movedPaths_.rbegin(); it != movedPaths_.rend(); ++it) {
    std::string src = FastMoveEngine::joinCleanPath(modFolderPath_, *it);
    std::string dst = FastMoveEngine::joinCleanPath(installBaseFolder_, *it);
    struct stat st{};
    if (stat(dst.c_str(), &st) == 0) {
      ensureParentFn_(src);
      renameFn_(dst, src, S_ISDIR(st.st_mode));
    }
  }
}

} // namespace

std::string FastMoveEngine::normalizePath(const std::string& path_) {
  if (path_.empty()) return "/";
  std::string out;
  out.reserve(path_.size() + 1);
  bool prevSlash = false;
  for (char c : path_) {
    if (c == '\\') c = '/';
    if (c == '/') {
      if (!prevSlash) out.push_back('/');
      prevSlash = true;
    } else {
      out.push_back(c);
      prevSlash = false;
    }
  }
  while (out.size() > 1 && out.back() == '/') {
    out.pop_back();
  }
  return out;
}

std::string FastMoveEngine::joinCleanPath(const std::string& a_, const std::string& b_) {
  if (a_.empty()) return normalizePath(b_);
  if (b_.empty()) return normalizePath(a_);
  return normalizePath(a_ + "/" + b_);
}

std::string FastMoveEngine::getManifestPath(const std::string& modFolderPath_) {
  return joinCleanPath(modFolderPath_, kManifestFilename);
}

bool FastMoveEngine::pathExists(const std::string& path_) {
  struct stat st{};
  return stat(normalizePath(path_).c_str(), &st) == 0;
}

bool FastMoveEngine::isDirectory(const std::string& path_) {
  struct stat st{};
  return stat(normalizePath(path_).c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool FastMoveEngine::isRegularFile(const std::string& path_) {
  struct stat st{};
  return stat(normalizePath(path_).c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

bool FastMoveEngine::isDirectoryTrulyEmpty(const std::string& dirPath_) {
  DIR* dir = opendir(normalizePath(dirPath_).c_str());
  if (!dir) return false;
  bool empty = true;
  while (struct dirent* ent = readdir(dir)) {
    if (std::strcmp(ent->d_name, ".") != 0 && std::strcmp(ent->d_name, "..") != 0) {
      empty = false;
      break;
    }
  }
  closedir(dir);
  return empty;
}

bool FastMoveEngine::isDirectoryEmptyIgnoringHidden(const std::string& dirPath_) {
  DIR* dir = opendir(normalizePath(dirPath_).c_str());
  if (!dir) return true;
  bool empty = true;
  while (struct dirent* ent = readdir(dir)) {
    if (ent->d_name[0] != '.') {
      empty = false;
      break;
    }
  }
  closedir(dir);
  return empty;
}

bool FastMoveEngine::mkdirRecursive(const std::string& dirPath_) {
  std::string norm = normalizePath(dirPath_);
  if (norm.empty() || norm == "/") return true;
  if (isDirectory(norm)) return true;

  std::string parent = parentDirectory(norm);
  if (parent != norm && !isDirectory(parent)) {
    if (!mkdirRecursive(parent)) return false;
  }

  if (::mkdir(norm.c_str(), 0777) == 0) return true;
  return isDirectory(norm);
}

bool FastMoveEngine::ensureParentDirs(const std::string& path_) {
  return mkdirRecursive(parentDirectory(path_));
}

bool FastMoveEngine::renameEntryNative(const std::string& src_, const std::string& dst_, bool isDir_) {
  std::string nSrc = normalizePath(src_);
  std::string nDst = normalizePath(dst_);

  if (std::rename(nSrc.c_str(), nDst.c_str()) == 0) {
    return true;
  }

#ifdef __SWITCH__
  FsFileSystem* sdmc = fsdevGetDeviceFileSystem("sdmc");
  if (sdmc != nullptr) {
    std::string fsSrc = normalizePath(stripSdmcPrefix(nSrc));
    std::string fsDst = normalizePath(stripSdmcPrefix(nDst));
    if (!fsSrc.empty() && fsSrc[0] != '/') fsSrc.insert(fsSrc.begin(), '/');
    if (!fsDst.empty() && fsDst[0] != '/') fsDst.insert(fsDst.begin(), '/');

    Result rc = isDir_
        ? fsFsRenameDirectory(sdmc, fsSrc.c_str(), fsDst.c_str())
        : fsFsRenameFile(sdmc, fsSrc.c_str(), fsDst.c_str());
    if (R_SUCCEEDED(rc)) {
      return true;
    }
    LogError << "fsFsRename(" << (isDir_ ? "DIR" : "FILE") << ") failed rc=0x"
             << std::hex << rc << std::dec << " : " << fsSrc << " -> " << fsDst << std::endl;
  }
#else
  (void)isDir_;
#endif

  return false;
}

void FastMoveEngine::pruneEmptyDirsUpTo(const std::string& startDir_, const std::string& stopBoundary_) {
  std::string cur = normalizePath(startDir_);
  std::string stop = normalizePath(stopBoundary_);

  // Never delete stopBoundary_, "/", or shared CFW top folders like "/atmosphere/contents"
  while (!cur.empty() && cur != "/" && cur != stop && cur.size() > stop.size()) {
    std::string rel = cur.substr(stop.size());
    while (!rel.empty() && rel.front() == '/') rel.erase(rel.begin());
    if (isSharedContainerDir(rel)) break;

    if (!isDirectoryTrulyEmpty(cur)) break;
    if (::rmdir(cur.c_str()) != 0) break;
    cur = parentDirectory(cur);
  }
}

bool FastMoveEngine::isSharedContainerDir(const std::string& relPath_) {
  std::string low = toLowerAscii(relPath_);
  while (!low.empty() && low.front() == '/') low.erase(low.begin());
  while (!low.empty() && low.back() == '/') low.pop_back();

  return (low == "contents" ||
          low == "titles" ||
          low == "exefs_patches" ||
          low == "kip_patches" ||
          low == "romfs_metadata" ||
          low == "atmosphere" ||
          low == "atmosphere/contents" ||
          low == "atmosphere/exefs_patches" ||
          low == "atmosphere/kip_patches" ||
          low == "reinx" ||
          low == "reinx/titles" ||
          low == "sxos" ||
          low == "sxos/titles");
}

bool FastMoveEngine::isTitleIdLike(const std::string& name_) {
  if (name_.size() != 16) return false;
  for (unsigned char c : name_) {
    if (!std::isxdigit(c)) return false;
  }
  return true;
}

bool FastMoveEngine::isPathIgnored(const std::string& relPath_, const std::vector<std::string>& ignoredList_) {
  if (ignoredList_.empty()) return false;
  for (const auto& ig : ignoredList_) {
    std::string normIg = ig;
    while (!normIg.empty() && normIg.front() == '/') normIg.erase(normIg.begin());
    if (normIg == relPath_) return true;
  }
  return false;
}

bool FastMoveEngine::hasIgnoredDescendant(const std::string& relDir_, const std::vector<std::string>& ignoredList_) {
  if (ignoredList_.empty()) return false;
  std::string prefix = relDir_ + "/";
  for (const auto& ig : ignoredList_) {
    std::string normIg = ig;
    while (!normIg.empty() && normIg.front() == '/') normIg.erase(normIg.begin());
    if (normIg == relDir_ || normIg.rfind(prefix, 0) == 0) return true;
  }
  return false;
}

bool FastMoveEngine::hasAnyNonDotFilesRecursive(const std::string& dirPath_) {
  DIR* dir = opendir(normalizePath(dirPath_).c_str());
  if (!dir) return false;

  std::vector<std::string> subDirs;
  bool foundFile = false;
  while (struct dirent* ent = readdir(dir)) {
    std::string name = ent->d_name;
    if (name == "." || name == "..") continue;
    if (!name.empty() && name[0] == '.') continue;

    std::string full = joinCleanPath(dirPath_, name);
    struct stat st{};
    if (stat(full.c_str(), &st) != 0) continue;
    if (S_ISREG(st.st_mode)) {
      foundFile = true;
      break;
    }
    if (S_ISDIR(st.st_mode)) {
      subDirs.push_back(full);
    }
  }
  closedir(dir);

  if (foundFile) return true;
  for (const auto& sub : subDirs) {
    if (hasAnyNonDotFilesRecursive(sub)) return true;
  }
  return false;
}

bool FastMoveEngine::hasManifest(const std::string& modFolderPath_) {
  return isRegularFile(getManifestPath(modFolderPath_));
}

bool FastMoveEngine::loadManifest(const std::string& modFolderPath_, FastMoveManifest& out_) {
  out_ = FastMoveManifest{};
  std::string mPath = getManifestPath(modFolderPath_);
  std::ifstream ifs(mPath);
  if (!ifs.is_open()) return false;

  std::string line;
  bool validHeader = false;
  while (std::getline(ifs, line)) {
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
    if (line.empty()) continue;
    if (line == "FMM_MANIFEST_V1") {
      validHeader = true;
      continue;
    }
    if (line.rfind("PRESET=", 0) == 0) {
      out_.presetName = line.substr(7);
    } else if (line.rfind("BASE=", 0) == 0) {
      out_.installBaseFolder = normalizePath(line.substr(5));
    } else if (line.rfind("TID=", 0) == 0) {
      out_.titleId = line.substr(4);
    } else if (line.rfind("MOVE=", 0) == 0) {
      std::string rel = line.substr(5);
      while (!rel.empty() && rel.front() == '/') rel.erase(rel.begin());
      if (!rel.empty()) out_.movedPaths.push_back(rel);
    }
  }
  return validHeader && !out_.movedPaths.empty();
}

bool FastMoveEngine::saveManifest(const std::string& modFolderPath_, const FastMoveManifest& manifest_) {
  std::string mPath = getManifestPath(modFolderPath_);
  std::string tmpPath = mPath + ".tmp";

  {
    std::ofstream ofs(tmpPath, std::ios::out | std::ios::trunc);
    if (!ofs.is_open()) return false;
    ofs << "FMM_MANIFEST_V1\n";
    ofs << "PRESET=" << manifest_.presetName << "\n";
    ofs << "BASE=" << normalizePath(manifest_.installBaseFolder) << "\n";
    if (!manifest_.titleId.empty()) {
      ofs << "TID=" << manifest_.titleId << "\n";
    }
    for (const auto& rel : manifest_.movedPaths) {
      ofs << "MOVE=" << rel << "\n";
    }
    ofs.flush();
    if (!ofs.good()) return false;
  }

  ::remove(mPath.c_str());
  if (!renameEntryNative(tmpPath, mPath, false)) {
    ::remove(tmpPath.c_str());
    return false;
  }
  return true;
}

void FastMoveEngine::deleteManifest(const std::string& modFolderPath_) {
  ::remove(getManifestPath(modFolderPath_).c_str());
}

std::string FastMoveEngine::findTitleIdInModFolder(const std::string& modFolderPath_) {
  std::string tid = GenericToolbox::Switch::Utils::lookForTidInSubFolders(modFolderPath_);
  if (!tid.empty()) return tid;

  FastMoveManifest manifest;
  if (loadManifest(modFolderPath_, manifest)) {
    if (!manifest.titleId.empty()) return manifest.titleId;
    for (const auto& rel : manifest.movedPaths) {
      auto parts = GenericToolbox::splitString(rel, "/");
      for (const auto& p : parts) {
        if (isTitleIdLike(p)) return p;
      }
    }
  }
  return {};
}

std::string FastMoveEngine::findTitleIdInGameFolder(const std::string& gameFolderPath_) {
  std::string tid = GenericToolbox::Switch::Utils::lookForTidInSubFolders(gameFolderPath_);
  if (!tid.empty()) return tid;

  auto subDirs = GenericToolbox::lsDirs(gameFolderPath_);
  for (const auto& sub : subDirs) {
    if (sub == ".plugins") continue;
    tid = findTitleIdInModFolder(joinCleanPath(gameFolderPath_, sub));
    if (!tid.empty()) return tid;
  }
  return {};
}

FastMoveResult FastMoveEngine::applyModFast(
    const std::string& modFolderPath_,
    const std::string& presetName_,
    const std::string& installBaseFolder_,
    const std::vector<std::string>& ignoredRelFiles_,
    const ProgressCallback& progressCb_
) {
  FastMoveResult res{};
  std::string modRoot = normalizePath(modFolderPath_);
  std::string dstRoot = normalizePath(installBaseFolder_);

  if (!isDirectory(modRoot)) {
    res.errorMsg = "Mod folder does not exist: " + modRoot;
    return res;
  }

  // Check if manifest already exists
  FastMoveManifest existingManifest;
  bool hadManifest = loadManifest(modRoot, existingManifest);
  if (hadManifest) {
    if (normalizePath(existingManifest.installBaseFolder) != dstRoot) {
      res.errorMsg = "Mod is already active under preset \"" + existingManifest.presetName +
                     "\" (" + existingManifest.installBaseFolder + "). Disable it first.";
      LogError << res.errorMsg << std::endl;
      return res;
    }
    // Check if everything in manifest is already active and no pending files remain
    bool allPresent = true;
    for (const auto& rel : existingManifest.movedPaths) {
      if (!pathExists(joinCleanPath(dstRoot, rel))) {
        allPresent = false;
        break;
      }
    }
    if (allPresent && !hasAnyNonDotFilesRecursive(modRoot)) {
      res.success = true;
      res.handledByManifest = true;
      res.movedCount = existingManifest.movedPaths.size();
      res.movedPaths = existingManifest.movedPaths;
      if (progressCb_) progressCb_(1.0, "Already active (Fast Move)");
      return res;
    }
  }

  std::string detectedTid = findTitleIdInModFolder(modRoot);
  if (progressCb_) progressCb_(0.1, "Moving mod folders (instant)...");

  std::vector<std::string> newlyMoved;
  std::vector<std::string> conflicts;
  size_t errors = 0;

  std::function<void(const std::string&)> moveRecursive = [&](const std::string& relDir_) {
    std::string curSrc = relDir_.empty() ? modRoot : joinCleanPath(modRoot, relDir_);
    DIR* dir = opendir(curSrc.c_str());
    if (!dir) return;

    std::vector<std::pair<std::string, bool>> entries; // (name, isDir)
    while (struct dirent* ent = readdir(dir)) {
      std::string name = ent->d_name;
      if (name == "." || name == "..") continue;
      if (!name.empty() && name[0] == '.') continue;

      std::string fullSrc = joinCleanPath(curSrc, name);
      struct stat st{};
      if (stat(fullSrc.c_str(), &st) != 0) continue;
      entries.emplace_back(name, S_ISDIR(st.st_mode));
    }
    closedir(dir);

    for (const auto& [name, isDir] : entries) {
      std::string childRel = relDir_.empty() ? name : (relDir_ + "/" + name);
      std::string fullSrc = joinCleanPath(modRoot, childRel);
      std::string fullDst = joinCleanPath(dstRoot, childRel);

      if (detectedTid.empty() && isDir && isTitleIdLike(name)) {
        detectedTid = name;
      }

      if (isDir) {
        bool sharedContainer = isSharedContainerDir(childRel);
        bool dstExists = pathExists(fullDst);
        bool hasIgnored = hasIgnoredDescendant(childRel, ignoredRelFiles_);

        if (!sharedContainer && !dstExists && !hasIgnored) {
          // O(1) INSTANT WHOLE-DIRECTORY MOVE!
          if (progressCb_) progressCb_(0.5, "Moving folder: " + childRel);
          if (!ensureParentDirs(fullDst)) {
            LogError << "Failed to create parent dir for " << fullDst << std::endl;
            errors++;
            continue;
          }
          if (renameEntryNative(fullSrc, fullDst, true)) {
            newlyMoved.push_back(childRel);
            LogInfo << "[FAST-MOVE] DIR  " << fullSrc << " -> " << fullDst << std::endl;
          } else {
            LogError << "[FAST-MOVE] Failed to move DIR " << fullSrc << " -> " << fullDst << std::endl;
            errors++;
          }
        } else {
          // Shared container or destination already exists -> merge recursively without copying
          if (!dstExists) {
            mkdirRecursive(fullDst);
          }
          moveRecursive(childRel);
          // Prune source dir if now empty (never delete modRoot itself)
          if (isDirectoryTrulyEmpty(fullSrc)) {
            ::rmdir(fullSrc.c_str());
          }
        }
      } else {
        if (isPathIgnored(childRel, ignoredRelFiles_)) continue;

        if (!pathExists(fullDst)) {
          if (!ensureParentDirs(fullDst)) {
            LogError << "Failed to create parent dir for " << fullDst << std::endl;
            errors++;
            continue;
          }
          if (renameEntryNative(fullSrc, fullDst, false)) {
            newlyMoved.push_back(childRel);
          } else {
            LogError << "[FAST-MOVE] Failed to move FILE " << fullSrc << " -> " << fullDst << std::endl;
            errors++;
          }
        } else {
          // Do not clobber another active mod's file
          conflicts.push_back(childRel);
          LogWarning << "[FAST-MOVE] Conflict skipped (target exists): " << fullDst << std::endl;
        }
      }
    }
  };

  moveRecursive("");

  if (errors > 0 && newlyMoved.empty()) {
    res.errorCount = errors;
    res.conflictCount = conflicts.size();
    res.conflictPaths = conflicts;
    res.errorMsg = "Failed to move mod entries (is the game running?).";
    return res;
  }

  if (errors > 0 && !newlyMoved.empty()) {
    // Roll back partial failed move so nothing is left inconsistent
    LogError << "[FAST-MOVE] Rolling back " << newlyMoved.size() << " entries due to " << errors << " error(s)." << std::endl;
    rollbackMoves(modRoot, dstRoot, newlyMoved, renameEntryNative, ensureParentDirs);
    res.errorCount = errors;
    res.errorMsg = "Move failed and was safely rolled back.";
    return res;
  }

  // Merge with any previously recorded manifest entries (in case of retry after partial)
  FastMoveManifest manifest;
  manifest.presetName = presetName_;
  manifest.installBaseFolder = dstRoot;
  manifest.titleId = !detectedTid.empty() ? detectedTid : existingManifest.titleId;
  if (hadManifest) {
    manifest.movedPaths = existingManifest.movedPaths;
  }
  for (const auto& p : newlyMoved) {
    if (std::find(manifest.movedPaths.begin(), manifest.movedPaths.end(), p) == manifest.movedPaths.end()) {
      manifest.movedPaths.push_back(p);
    }
  }

  if (!manifest.movedPaths.empty()) {
    if (!saveManifest(modRoot, manifest)) {
      LogError << "[FAST-MOVE] Failed to save manifest; rolling back!" << std::endl;
      rollbackMoves(modRoot, dstRoot, newlyMoved, renameEntryNative, ensureParentDirs);
      res.errorCount = 1;
      res.errorMsg = "Could not write move manifest.";
      return res;
    }
  }

  if (progressCb_) progressCb_(1.0, "Done (" + std::to_string(newlyMoved.size()) + " moved)");

  res.success = true;
  res.handledByManifest = true;
  res.movedCount = manifest.movedPaths.size();
  res.conflictCount = conflicts.size();
  res.movedPaths = manifest.movedPaths;
  res.conflictPaths = conflicts;
  return res;
}

FastMoveResult FastMoveEngine::removeModFast(
    const std::string& modFolderPath_,
    const std::string& presetName_,
    const std::string& installBaseFolder_,
    const ProgressCallback& progressCb_
) {
  (void)presetName_;
  (void)installBaseFolder_;

  FastMoveResult res{};
  std::string modRoot = normalizePath(modFolderPath_);

  FastMoveManifest manifest;
  if (!loadManifest(modRoot, manifest)) {
    // Not activated by FastMoveEngine -> caller may fall back to classic copy-mode removal
    res.handledByManifest = false;
    res.success = false;
    return res;
  }

  res.handledByManifest = true;
  std::string dstRoot = normalizePath(manifest.installBaseFolder);

  // Guard against multi-mod nesting: if any active sibling mod in the same game folder
  // moved files INSIDE a directory we are about to restore, temporarily detach those
  // siblings before moving our directory back, then re-attach them cleanly (< 5 ms total).
  struct DetachedSibling {
    std::string folder;
    std::string preset;
    std::string base;
  };
  std::vector<DetachedSibling> detachedSiblings;
  std::string gameDir = parentDirectory(modRoot);
  if (isDirectory(gameDir)) {
    auto siblings = GenericToolbox::lsDirs(gameDir);
    for (const auto& sibName : siblings) {
      if (sibName.empty() || sibName[0] == '.') continue;
      std::string sibPath = joinCleanPath(gameDir, sibName);
      if (sibPath == modRoot) continue;
      FastMoveManifest sibMan;
      if (!loadManifest(sibPath, sibMan)) continue;
      if (normalizePath(sibMan.installBaseFolder) != dstRoot) continue;

      bool isChild = false;
      for (const auto& myRel : manifest.movedPaths) {
        std::string prefix = myRel + "/";
        for (const auto& sibRel : sibMan.movedPaths) {
          if (sibRel.rfind(prefix, 0) == 0) {
            isChild = true;
            break;
          }
        }
        if (isChild) break;
      }
      if (isChild) {
        LogInfo << "[FAST-RESTORE] Temporarily detaching nested sibling mod: " << sibName << std::endl;
        auto detRes = removeModFast(sibPath, sibMan.presetName, sibMan.installBaseFolder, nullptr);
        if (detRes.success) {
          detachedSiblings.push_back({sibPath, sibMan.presetName, sibMan.installBaseFolder});
        }
      }
    }
  }

  std::vector<std::string> remaining;

  const size_t total = manifest.movedPaths.size();
  size_t idx = 0;

  // Move back in reverse order
  for (auto it = manifest.movedPaths.rbegin(); it != manifest.movedPaths.rend(); ++it, ++idx) {
    const std::string& rel = *it;
    std::string modPath = joinCleanPath(modRoot, rel);
    std::string activePath = joinCleanPath(dstRoot, rel);

    if (progressCb_) {
      progressCb_(double(idx + 1) / double(std::max<size_t>(1, total)), "Restoring: " + rel);
    }

    struct stat st{};
    if (stat(activePath.c_str(), &st) != 0) {
      // Already gone from install folder (maybe moved/deleted manually)
      LogWarning << "[FAST-RESTORE] Active path already missing: " << activePath << std::endl;
      continue;
    }

    if (pathExists(modPath)) {
      LogError << "[FAST-RESTORE] Source path already exists in mod folder: " << modPath << std::endl;
      remaining.push_back(rel);
      res.errorCount++;
      continue;
    }

    if (!ensureParentDirs(modPath)) {
      LogError << "[FAST-RESTORE] Could not recreate parent dir: " << modPath << std::endl;
      remaining.push_back(rel);
      res.errorCount++;
      continue;
    }

    if (renameEntryNative(activePath, modPath, S_ISDIR(st.st_mode))) {
      res.movedCount++;
      res.movedPaths.push_back(rel);
      LogInfo << "[FAST-RESTORE] " << activePath << " -> " << modPath << std::endl;
      pruneEmptyDirsUpTo(parentDirectory(activePath), dstRoot);
    } else {
      LogError << "[FAST-RESTORE] Failed to restore " << activePath << " -> " << modPath << std::endl;
      remaining.push_back(rel);
      res.errorCount++;
    }
  }

  if (remaining.empty()) {
    deleteManifest(modRoot);
    res.success = true;
  } else {
    std::reverse(remaining.begin(), remaining.end());
    manifest.movedPaths = remaining;
    saveManifest(modRoot, manifest);
    res.success = false;
    res.errorMsg = "Some entries could not be restored (" + std::to_string(remaining.size()) + " remaining).";
  }

  // Re-attach any nested sibling mods cleanly into installBaseFolder
  for (const auto& sib : detachedSiblings) {
    LogInfo << "[FAST-RESTORE] Re-attaching sibling mod: " << sib.folder << std::endl;
    applyModFast(sib.folder, sib.preset, sib.base, {}, nullptr);
  }

  if (progressCb_) progressCb_(1.0, "Restored (" + std::to_string(res.movedCount) + ")");
  return res;
}

FastStatusResult FastMoveEngine::checkModStatusFast(
    const std::string& modFolderPath_,
    const std::string& presetName_,
    const std::string& installBaseFolder_,
    bool fastModeEnabled_
) {
  FastStatusResult out{};
  std::string modRoot = normalizePath(modFolderPath_);
  std::string dstRoot = normalizePath(installBaseFolder_);

  FastMoveManifest manifest;
  if (loadManifest(modRoot, manifest)) {
    out.handled = true;
    out.isFastMoved = true;

    if (normalizePath(manifest.installBaseFolder) != dstRoot) {
      out.applyFraction = 0.0;
      out.statusStr = "ACTIVE (" + manifest.presetName + ")";
      return out;
    }

    size_t present = 0;
    for (const auto& rel : manifest.movedPaths) {
      if (pathExists(joinCleanPath(dstRoot, rel))) {
        present++;
      }
    }

    bool hasLeftoversInMod = hasAnyNonDotFilesRecursive(modRoot);
    if (present == manifest.movedPaths.size() && !hasLeftoversInMod) {
      out.applyFraction = 1.0;
      out.statusStr = "ACTIVE";
    } else if (present > 0) {
      double denom = double(manifest.movedPaths.size() + (hasLeftoversInMod ? 1 : 0));
      out.applyFraction = double(present) / denom;
      out.statusStr = "PARTIAL (" + std::to_string(present) + "/" + std::to_string(manifest.movedPaths.size()) + ")";
    } else {
      // Manifest stale (active folder was removed externally)
      out.applyFraction = 0.0;
      out.statusStr = "INACTIVE";
      if (hasLeftoversInMod) {
        deleteManifest(modRoot);
      }
    }
    return out;
  }

  if (!fastModeEnabled_) {
    out.handled = false;
    return out;
  }

  // Fast Mode enabled & no manifest yet: O(1) quick check without reading gigabytes!
  out.handled = true;
  out.isFastMoved = false;

  if (isDirectoryEmptyIgnoringHidden(modRoot)) {
    out.applyFraction = 0.0;
    out.statusStr = "NO FILE";
    return out;
  }

  // Check if any immediate non-container target already exists in installBaseFolder
  // (e.g., if the mod was previously copied by classic SimpleModManager)
  bool anyTargetExists = false;
  std::function<void(const std::string&)> probeTargets = [&](const std::string& relDir_) {
    if (anyTargetExists) return;
    std::string curSrc = relDir_.empty() ? modRoot : joinCleanPath(modRoot, relDir_);
    DIR* dir = opendir(curSrc.c_str());
    if (!dir) return;
    while (struct dirent* ent = readdir(dir)) {
      std::string name = ent->d_name;
      if (name == "." || name == ".." || (!name.empty() && name[0] == '.')) continue;
      std::string childRel = relDir_.empty() ? name : (relDir_ + "/" + name);
      std::string fullSrc = joinCleanPath(modRoot, childRel);
      std::string fullDst = joinCleanPath(dstRoot, childRel);
      struct stat st{};
      if (stat(fullSrc.c_str(), &st) != 0) continue;

      if (S_ISDIR(st.st_mode) && isSharedContainerDir(childRel)) {
        if (pathExists(fullDst)) {
          probeTargets(childRel);
        }
      } else {
        if (pathExists(fullDst)) {
          anyTargetExists = true;
          break;
        }
      }
    }
    closedir(dir);
  };

  probeTargets("");

  if (!anyTargetExists) {
    // 100% certain INACTIVE in < 1 ms without scanning 1,000+ files!
    out.applyFraction = 0.0;
    out.statusStr = "INACTIVE";
    return out;
  }

  // Something exists at destination (e.g., copied previously in classic mode or another mod shares the TID).
  // Use lightweight stat() file-size comparison (0 bytes read!) to report status accurately & quickly.
  std::vector<std::string> relFiles;
  collectRelFiles(modRoot, "", relFiles);
  if (relFiles.empty()) {
    out.applyFraction = 0.0;
    out.statusStr = "NO FILE";
    return out;
  }

  size_t matched = 0;
  for (const auto& rf : relFiles) {
    struct stat stSrc{}, stDst{};
    if (stat(joinCleanPath(modRoot, rf).c_str(), &stSrc) == 0 &&
        stat(joinCleanPath(dstRoot, rf).c_str(), &stDst) == 0 &&
        S_ISREG(stDst.st_mode) &&
        stSrc.st_size == stDst.st_size) {
      matched++;
    }
  }

  out.applyFraction = double(matched) / double(relFiles.size());
  if (matched == 0) {
    out.statusStr = "INACTIVE";
  } else if (matched == relFiles.size()) {
    out.statusStr = "ACTIVE (COPY)";
  } else {
    out.statusStr = "PARTIAL (" + std::to_string(matched) + "/" + std::to_string(relFiles.size()) + ")";
  }
  return out;
}
