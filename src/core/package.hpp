// Opens Clickteam input packages (.cci, .ccn, or iOS .ipa zip archives)
// and extracts game binary data, bundle shaders, and bundle PNGs.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace pb {

struct BundleFile {
    std::string name;  // Basename (e.g. "default.fsh" or "AppIcon60x60@2x.png")
    std::vector<uint8_t> data;
};

struct PackageInfo {
    std::string kind;          // "ipa" or "cci"
    std::string display_name;
    std::string bundle_id, version;
    std::string data_entry;    // Path of .cci inside .ipa
    std::vector<uint8_t> game_data;
    std::vector<uint8_t> icon;
    std::string icon_ext;
    std::vector<BundleFile> shaders;      // .vsh / .fsh files found inside .ipa/.app
    std::vector<BundleFile> bundle_pngs;  // Root .png files found inside .ipa/.app
};

PackageInfo open_package(const std::string& path);
PackageInfo open_package_data(std::vector<uint8_t> file, const std::string& name);

// Collects .vsh/.fsh shaders and root .png assets from a filesystem .app directory.
void collect_app_dir_extras(const std::string& app_dir, PackageInfo& info);

bool read_bplist_strings(const std::vector<uint8_t>& data,
                         std::vector<std::pair<std::string, std::string>>& out);

}  // namespace pb
