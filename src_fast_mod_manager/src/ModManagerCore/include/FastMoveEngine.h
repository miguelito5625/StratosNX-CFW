//
// FastMoveEngine.h — Instant O(1) zero-copy mod activation/deactivation via rename()
// Created for FastModManager (StratosNX CFW fork of SimpleModManager)
//

#ifndef FASTMODMANAGER_FASTMOVEENGINE_H
#define FASTMODMANAGER_FASTMOVEENGINE_H

#include <functional>
#include <string>
#include <vector>

struct FastMoveManifest {
  std::string presetName{};
  std::string installBaseFolder{};
  std::string titleId{};
  std::vector<std::string> movedPaths{}; // relative paths from mod root (no leading '/')
};

struct FastMoveResult {
  bool success{false};
  bool handledByManifest{false};
  size_t movedCount{0};
  size_t conflictCount{0};
  size_t errorCount{0};
  std::string errorMsg{};
  std::vector<std::string> movedPaths{};
  std::vector<std::string> conflictPaths{};
};

struct FastStatusResult {
  bool handled{false};
  bool isFastMoved{false};
  double applyFraction{0.0};
  std::string statusStr{"INACTIVE"};
};

class FastMoveEngine {
public:
  static constexpr const char* kManifestFilename = ".fmm_move_manifest.txt";

  using ProgressCallback = std::function<void(double progress, const std::string& label)>;

  static std::string normalizePath(const std::string& path_);
  static std::string joinCleanPath(const std::string& a_, const std::string& b_);
  static std::string getManifestPath(const std::string& modFolderPath_);
  static bool hasManifest(const std::string& modFolderPath_);
  static bool loadManifest(const std::string& modFolderPath_, FastMoveManifest& out_);
  static bool saveManifest(const std::string& modFolderPath_, const FastMoveManifest& manifest_);
  static void deleteManifest(const std::string& modFolderPath_);

  // Looks for a 16-hex Title ID in subfolders first, then falls back to any active .fmm_move_manifest.txt
  static std::string findTitleIdInGameFolder(const std::string& gameFolderPath_);
  static std::string findTitleIdInModFolder(const std::string& modFolderPath_);

  // Instant O(1) folder/file rename activation
  static FastMoveResult applyModFast(
      const std::string& modFolderPath_,
      const std::string& presetName_,
      const std::string& installBaseFolder_,
      const std::vector<std::string>& ignoredRelFiles_ = {},
      const ProgressCallback& progressCb_ = nullptr
  );

  // Instant O(1) folder/file rename deactivation (returns handledByManifest=false if mod was not fast-moved)
  static FastMoveResult removeModFast(
      const std::string& modFolderPath_,
      const std::string& presetName_,
      const std::string& installBaseFolder_,
      const ProgressCallback& progressCb_ = nullptr
  );

  // Instant status check (<1 ms via manifest or lightweight stat() check, 0 file bytes read)
  static FastStatusResult checkModStatusFast(
      const std::string& modFolderPath_,
      const std::string& presetName_,
      const std::string& installBaseFolder_,
      bool fastModeEnabled_
  );

private:
  static bool pathExists(const std::string& path_);
  static bool isDirectory(const std::string& path_);
  static bool isRegularFile(const std::string& path_);
  static bool isDirectoryEmptyIgnoringHidden(const std::string& dirPath_);
  static bool isDirectoryTrulyEmpty(const std::string& dirPath_);
  static bool ensureParentDirs(const std::string& path_);
  static bool mkdirRecursive(const std::string& dirPath_);
  static bool renameEntryNative(const std::string& src_, const std::string& dst_, bool isDir_);
  static void pruneEmptyDirsUpTo(const std::string& startDir_, const std::string& stopBoundary_);
  static bool isSharedContainerDir(const std::string& relPath_);
  static bool isTitleIdLike(const std::string& name_);
  static bool isPathIgnored(const std::string& relPath_, const std::vector<std::string>& ignoredList_);
  static bool hasIgnoredDescendant(const std::string& relDir_, const std::vector<std::string>& ignoredList_);
  static bool hasAnyNonDotFilesRecursive(const std::string& dirPath_);
};

#endif // FASTMODMANAGER_FASTMOVEENGINE_H
