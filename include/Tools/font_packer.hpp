#pragma once

#include <cstdint>
#include <filesystem>

// Forward-declare FreeType handle so consumers of this header don't pull in msdfgen headers
namespace msdfgen
{
    class FreetypeHandle;
}

namespace WesternRaccoon::Tools::FontPacker
{

    namespace fs = std::filesystem;

    constexpr int DEFAULT_ATLAS_SIZE = 512;
    constexpr double PIXEL_RANGE = 4.0;

    struct FontPackOptions
    {
        fs::path input_file;
        fs::path out_texture_dir;
        fs::path out_font_dir;
        int atlas_size = DEFAULT_ATLAS_SIZE;
    };

    struct FontJob
    {
        fs::path source_path;
        uint32_t font_uuid = 0;
        uint32_t texture_uuid = 0;
    };

    /// @brief Parses `<uuid>_<texture_uuid>_<custom-name>.ttf` (case-insensitive).
    [[nodiscard]] bool parse_font_filename(const fs::path &file_path, FontJob &out_job);

    /// @brief Generates the MSDF `.png` atlas and `.fntb` binary file for a single validated font job.
    [[nodiscard]] bool pack_single_font(
        msdfgen::FreetypeHandle *ft,
        const FontJob &job,
        const FontPackOptions &opts);

} // namespace WesternRaccoon::Tools::FontPacker
