// Launchpad's persisted layout, %LOCALAPPDATA%\Atrium\launchpad.json:
// root order (apps, "#microsoft", "#system", "folder:<n>"), user folders,
// hidden apps, and optional per-category ordering/folders/pins/exclusions.
#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace atrium {

struct LaunchpadFolder {
    std::wstring id;                // "folder:<n>"
    std::wstring name;
    std::vector<std::wstring> apps; // catalog app IDs in order
};

struct LaunchpadCategory {
    std::wstring id;                      // "preset:office" ... or "cat:<n>"
    std::wstring preset;                  // "office" | "dev" | "web" | "social" | "media" | "system", or empty for user custom
    std::wstring name;                    // empty => preset's localized title; custom => user's name
    std::vector<std::wstring> order;      // per-category tile & folder order
    std::vector<LaunchpadFolder> folders; // custom folders created inside THIS category
    std::vector<std::wstring> pinned;     // app IDs manually added to this category
    std::vector<std::wstring> excluded;   // app IDs manually removed from this preset category
};

struct LaunchpadLayout {
    std::vector<std::wstring> order;
    std::vector<LaunchpadFolder> folders;
    std::vector<std::wstring> hidden;
    std::vector<LaunchpadCategory> categories;
    bool categoriesInitialized = false;
    std::wstring NewCategoryId() const;
    std::wstring NewFolderId() const;
    void Clamp();
};

LaunchpadLayout LoadLaunchpadLayout();
bool SaveLaunchpadLayout(const LaunchpadLayout& layout);
bool ParseLaunchpadLayoutJson(std::wstring_view text, LaunchpadLayout& layout);
std::wstring SerializeLaunchpadLayoutJson(const LaunchpadLayout& layout);

} // namespace atrium
