#include "Tools/font_packer.hpp"

#include <CLI/CLI.hpp>
#include <msdf-atlas-gen/msdf-atlas-gen.h>

#include <filesystem>
#include <iostream>

using namespace WesternRaccoon::Tools::FontPacker;
namespace fs = std::filesystem;

int main(int argc, char** argv) {
    CLI::App app{"Western Raccoon Engine — Single-File MSDF Font Atlas Compiler"};
    FontPackOptions opts;

    app.add_option("-i,--input", opts.input_file, "Single input .ttf font file path (<uuid>_<texture_uuid>_<name>.ttf).")
        ->required()
        ->check(CLI::ExistingFile);

    app.add_option("-t,--out-texture-dir", opts.out_texture_dir, "Destination directory for generated <texture_uuid>.png.")
        ->required();

    app.add_option("-f,--out-font-dir", opts.out_font_dir, "Destination directory for generated <uuid>.fntb.")
        ->required();

    app.add_option("-s,--atlas-size", opts.atlas_size, "Width and height (in pixels) of the square atlas (64..8192).")
        ->check(CLI::Range(64, 8192));

    CLI11_PARSE(app, argc, argv);

    FontJob job;
    if (!parse_font_filename(opts.input_file, job)) {
        std::cerr << "[Warn] Skipping file not matching <uuid>_<texture_uuid>_<custom-name>.ttf: "
                  << opts.input_file << "\n";
        return 0;
    }

    std::error_code ec;
    fs::create_directories(opts.out_texture_dir, ec);
    if (ec) {
        std::cerr << "[Error] Failed to create texture output directory: " << ec.message() << "\n";
        return 1;
    }

    fs::create_directories(opts.out_font_dir, ec);
    if (ec) {
        std::cerr << "[Error] Failed to create font output directory: " << ec.message() << "\n";
        return 1;
    }

    msdfgen::FreetypeHandle* ft = msdfgen::initializeFreetype();
    if (!ft) {
        std::cerr << "[Error] Failed to initialize FreeType.\n";
        return 1;
    }

    std::cout << "[font_bit_util] Packing font " << job.font_uuid
              << " -> texture " << job.texture_uuid << ".png ("
              << opts.atlas_size << "x" << opts.atlas_size << ") ...\n";

    bool ok = pack_single_font(ft, job, opts);
    msdfgen::deinitializeFreetype(ft);
    return ok ? 0 : 1;
}
