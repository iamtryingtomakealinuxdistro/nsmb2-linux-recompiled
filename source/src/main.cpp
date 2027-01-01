#include "dump.h"
#include "frontend/frontend.h"
#include "game_code.h"
#include "kernel/kernel.h"
#include "loader.h"
#include "log.h"
#include "memory.h"
#include "platform.h"
#include "rom_prompt.h"
#include "save_storage.h"
#include "video/internal.h"

#include <SDL3/SDL.h>
#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>

namespace game_code {
const RecompEntry *functions() { return recomp_functions; }
size_t function_count() { return recomp_function_count; }
}

namespace {
constexpr uint64_t europe_title = 0x000400000007AF00;
constexpr const char *cartridge_required =
    "Select a decrypted European New Super Mario Bros. 2 ROM (CTR-P-ABEP, original revision).\n"
    "Supported extensions: .3ds, .cci, .cxi.";

std::string utf8_path(const std::filesystem::path &path) {
    const auto utf8 = path.u8string();
    return std::string(utf8.begin(), utf8.end());
}

std::filesystem::path settings_file() {
    return platform::data_dir() / "settings.ini";
}

std::string settings_text() {
    std::ifstream input(settings_file());
    return std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
}

// The European cartridge image chosen on an earlier launch, if it is still there.
std::filesystem::path remembered_cartridge() {
    std::error_code error;
    const std::string text = settings_text();
    for (size_t start = 0; start < text.size();) {
        size_t end = text.find('\n', start);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("game_path=", 0) == 0) {
            const std::string value = line.substr(10);
            if (!value.empty()) {
                const auto path = std::filesystem::u8path(value);
                if (std::filesystem::is_regular_file(path, error) && peek_program_id(path) == europe_title)
                    return path;
            }
        }
        start = end + 1;
    }
    return {};
}

// Keep the chosen cartridge image in settings.ini so later launches start
// straight into the game instead of asking again.
void remember_cartridge(const std::filesystem::path &rom) {
    const auto utf8 = rom.u8string();
    const std::string value(utf8.begin(), utf8.end());
    const std::string input = settings_text();
    std::string output;
    bool replaced = false;
    for (size_t start = 0; start < input.size();) {
        size_t end = input.find('\n', start);
        if (end == std::string::npos) end = input.size();
        std::string line = input.substr(start, end - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("game_path=", 0) == 0) {
            output += "game_path=" + value + "\n";
            replaced = true;
        } else {
            output += line;
            output += "\n";
        }
        start = end + 1;
    }
    if (!replaced) output += "game_path=" + value + "\n";
    // Write beside the original and swap it in, so a failed write never leaves
    // a cut-off settings.ini behind.
    auto pending = settings_file();
    pending += ".tmp";
    {
        std::ofstream file(pending, std::ios::trunc);
        file << output;
    }
    if (!MoveFileExW(pending.wstring().c_str(), settings_file().wstring().c_str(), MOVEFILE_REPLACE_EXISTING)) {
        std::error_code error;
        std::filesystem::remove(pending, error);
        std::ofstream file(settings_file(), std::ios::trunc);
        file << output;
    }
}

bool valid_cartridge(const std::filesystem::path &image);

// First-launch prompt: asks for the player's own European cartridge image.
std::filesystem::path pick_cartridge() {
    const std::string chosen = rom_prompt::show(valid_cartridge);
    if (chosen.empty()) return {};
    LOG("startup: selected ROM %s", chosen.c_str());
    return std::filesystem::u8path(chosen);
}

LONG WINAPI report_access_violation(EXCEPTION_POINTERS *info) {
    const auto &record = *info->ExceptionRecord;
    if (record.ExceptionCode != EXCEPTION_ACCESS_VIOLATION || record.NumberParameters < 2)
        return EXCEPTION_CONTINUE_SEARCH;

    HMODULE module = nullptr;
    char path[MAX_PATH + 1]{};
    const auto instruction = reinterpret_cast<uintptr_t>(record.ExceptionAddress);
    const auto operation = record.ExceptionInformation[0];
    const char *kind = operation == 0 ? "read" : operation == 1 ? "write" : operation == 8 ? "execute" : "access";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(instruction), &module) && GetModuleFileNameA(module, path, MAX_PATH)) {
        const char *name = std::strrchr(path, '\\');
        LOG("Windows access violation (0xc0000005): %s in %s+0x%llx", kind, name ? name + 1 : path,
            static_cast<unsigned long long>(instruction - reinterpret_cast<uintptr_t>(module)));
    } else {
        LOG("Windows access violation (0xc0000005): %s outside a loaded module", kind);
    }
    uint32_t guest = 0;
    if (recomp_mem && mem::guest_address(reinterpret_cast<void *>(record.ExceptionInformation[1]), &guest))
        LOG("guest address: %08x", guest);
    std::fflush(stderr);
    return EXCEPTION_CONTINUE_SEARCH;
}

constexpr std::array<uint8_t, 32> expected_code = {
    0x59, 0x60, 0x68, 0xed, 0xc3, 0x50, 0x8a, 0xa8, 0x82, 0x2c, 0xc3, 0x89, 0x46, 0x1b, 0x58, 0x5d,
    0x53, 0x08, 0x75, 0xb0, 0x2a, 0x66, 0x07, 0x0f, 0xc0, 0xaf, 0x25, 0xfe, 0x88, 0xe9, 0x8c, 0x94,
};

bool code_supported(const std::vector<uint8_t> &code) {
    if (code.size() != 0x503000) return false;
    std::array<uint8_t, 32> hash{};
    const auto status = BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, const_cast<PUCHAR>(code.data()),
                                   static_cast<ULONG>(code.size()), hash.data(), static_cast<ULONG>(hash.size()));
    return status >= 0 && hash == expected_code;
}

// True for a decrypted European original-revision image (.3ds, .cci or .cxi).
bool valid_cartridge(const std::filesystem::path &image) {
    if (peek_program_id(image) != europe_title) return false;
    open_dump(image);
    return code_supported(dump().code());
}

GameImage load(const char *path) {
    const auto image = std::filesystem::u8path(path);
    if (peek_program_id(image) != europe_title)
        fatal("%s\n\nSelected file: %s", cartridge_required, path);
    open_dump(image);
    if (!code_supported(dump().code())) fatal("%s", cartridge_required);
    mem::init();
    return load_game();
}

int verify_native_startup(const char *path) {
    const auto image = load(path);
    constexpr uint32_t address = 0x00100024;
    const auto *first = game_code::functions();
    const auto *end = first + game_code::function_count();
    const auto *entry = std::lower_bound(first, end, address,
        [](const RecompEntry &item, uint32_t target) { return item.addr < target; });
    if (entry == end || entry->addr != address) fatal("The original BSS initialization routine is missing");
    const uint32_t start = image.data_end;
    const uint32_t size = image.bss_size;
    std::fill_n(mem::ptr(start), size, uint8_t{0xa5});
    *mem::ptr(start - 1) = 0x4b;
    *mem::ptr(start + size) = 0x37;
    Ctx state{};
    entry->fn(&state);
    const bool cleared = std::all_of(mem::ptr(start), mem::ptr(start) + size,
                                     [](uint8_t byte) { return byte == 0; });
    if (!cleared || state.r[0] != start + size || state.r[1] != start + size ||
        *mem::ptr(start - 1) != 0x4b || *mem::ptr(start + size) != 0x37)
        fatal("The recompiled BSS initialization routine produced incorrect results");
    std::printf("Native ARM routine at 0x%08x cleared %u bytes and preserved its boundaries\n", address, size);
    return 0;
}

int verify_sort_callback(const char *path) {
    load(path);
    constexpr uint32_t sort = 0x0045c90c;
    constexpr uint32_t comparator = 0x0039141c;
    constexpr uint32_t page = mem::HEAP_BASE;
    constexpr uint32_t stack = page + mem::PAGE;
    constexpr uint32_t list = page + 16;
    constexpr uint32_t first = page + 32;
    constexpr uint32_t second = page + 96;
    constexpr uint32_t inactive = page + 160;
    mem::commit(page, mem::PAGE);
    mem::write32(page, 3);
    mem::write32(page + 8, list);
    mem::write32(list, inactive);
    mem::write32(list + 4, second);
    mem::write32(list + 8, first);
    mem::ptr(first)[29] = 1;
    mem::ptr(second)[29] = 2;
    mem::ptr(first)[32] = 1;
    mem::ptr(second)[32] = 1;

    Ctx state{};
    state.r[0] = page;
    state.r[1] = comparator;
    state.r[13] = stack;
    recomp_call_indirect(&state, sort);
    if (mem::read32(list) != first || mem::read32(list + 4) != second ||
        mem::read32(list + 8) != inactive || state.r[13] != stack)
        fatal("The recompiled sort callback did not order the three records correctly");
    std::puts("The recompiled sort called the ARM comparator and ordered the records correctly");
    return 0;
}

int verify_texture_updates() {
    constexpr uint32_t width = 32, height = 24;
    std::array<uint8_t, width * height> compressed{};
    uint32_t seed = 0x9b31a59u;
    for (auto &byte : compressed) {
        seed = seed * 1664525u + 1013904223u;
        byte = uint8_t(seed >> 24);
    }
    pica::Texture texture{};
    texture.data = compressed.data();
    texture.bytes = static_cast<uint32_t>(compressed.size());
    texture.width = width;
    texture.height = height;
    texture.format = 13; // ETC1 with 4-bit alpha
    texture.mag_linear = false;
    texture.wrap_s = texture.wrap_t = 0;
    std::array<uint8_t, width * height * 4> reference{}, incremental{};
    pica::decode_texture(texture, incremental.data());
    for (uint32_t y = 0; y < height; ++y) {
        for (uint32_t x = 0; x < width; ++x) {
            const auto sample = pica::sample_texture(texture, (x + 0.5f) / width, (height - y - 0.5f) / height);
            const auto *pixel = incremental.data() + (y * width + x) * 4;
            if (pixel[0] != sample.r || pixel[1] != sample.g || pixel[2] != sample.b || pixel[3] != sample.a)
                fatal("ETC1A4 full decode differs from texture sampling at %u,%u", x, y);
        }
    }

    auto previous = compressed;
    for (const size_t offset : {size_t{0}, size_t{8}, size_t{21}, compressed.size() - 1}) {
        compressed[offset] ^= 0x7b;
        pica::update_etc1a4(texture, previous.data(), incremental.data());
        pica::decode_texture(texture, reference.data());
        if (incremental != reference || previous != compressed)
            fatal("ETC1A4 block cache differs from full decode after changing byte %zu", offset);
    }
    std::puts("ETC1A4 full decode and incremental updates match texture sampling and reference decoding");
    return 0;
}

int verify_display_colors() {
    std::array<uint8_t, 8 * 8 * 2> render_target{}, scanout{};
    constexpr uint32_t gx_rgb565 = 2u << 8 | 2u << 12;
    struct Sample {
        pica::Rgba color;
        uint16_t packed;
    };
    constexpr std::array<Sample, 6> samples = {{
        {{0, 0, 0, 255}, 0x0000},
        {{132, 130, 132, 255}, 0x8410},
        {{255, 255, 255, 255}, 0xffff},
        {{255, 0, 0, 255}, 0xf800},
        {{0, 255, 0, 255}, 0x07e0},
        {{0, 0, 255, 255}, 0x001f},
    }};
    const auto format = pica::render_target_format(3u << 16);
    if (pica::render_target_format(2u << 16) != pica::FB_RGB5A1)
        fatal("PICA RGB5A1 render-target format was decoded incorrectly");
    for (uint32_t x = 0; x < samples.size(); ++x)
        pica::fb_encode(format, samples[x].color, render_target.data() + pica::morton8(x, 0) * 2);
    pica::convert_transfer(render_target.data(), 8, 8, scanout.data(), 8, 8, gx_rgb565);
    for (uint32_t x = 0; x < samples.size(); ++x) {
        if (pica::load16(scanout.data() + x * 2) != samples[x].packed)
            fatal("PICA RGB565 display transfer changed the packed color at pixel %u", x);
    }
    std::puts("PICA render targets preserve RGB565 colors through the display transfer");
    return 0;
}

void play(const char *path) {
    const auto image = load(path);
    LOG("startup: opening save storage");
    nsmb2::lock_save_directory(platform::state_dir());
    LOG("startup: initializing the game kernel");
    kernel::init(image);
    kernel::run(image);
}
}

int wmain(int argc, wchar_t **argv) {
    SetUnhandledExceptionFilter(report_access_violation);
    const std::wstring_view option = argc > 1 ? argv[1] : L"";
    if (argc == 2 && option == L"--verify-textures") return verify_texture_updates();
    if (argc == 2 && option == L"--verify-display-colors") return verify_display_colors();
    if (argc == 3 && option == L"--verify-sort-callback")
        return verify_sort_callback(utf8_path(argv[2]).c_str());
    const bool verify = argc == 3 && option == L"--verify-startup";
    if ((argc > 2 && !verify) || (argc == 2 && option == L"--help")) {
        std::puts("NewSuperMarioBros2 [path to a decrypted European ROM (.3ds, .cci, .cxi)]");
        return argc > 2 ? 2 : 0;
    }
    log_cfg::init();
    if (verify) return verify_native_startup(utf8_path(argv[2]).c_str());
    if (!std::getenv("NSMB2_NO_DIALOG")) {
        fatal_hook = [](const char *message) {
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "New Super Mario Bros. 2", message, nullptr);
        };
    }
    const char *base = SDL_GetBasePath();
    const auto directory = std::filesystem::u8path(base ? base : ".");
    std::filesystem::path image;
    if (argc == 2) {
        image = argv[1];
    } else {
        image = directory / "NSMB2-EUR.cxi";
        if (!std::filesystem::is_regular_file(image)) image = directory / ".." / "extracted" / "NSMB2-EUR.cxi";
        if (!std::filesystem::is_regular_file(image)) image = remembered_cartridge();
        if (!std::filesystem::is_regular_file(image)) {
            if (std::getenv("NSMB2_NO_DIALOG")) fatal("%s", cartridge_required);
            image = pick_cartridge();
            if (image.empty()) return 0;
            remember_cartridge(image);
        }
    }
    const auto path = utf8_path(image);
    if (!std::filesystem::is_regular_file(image)) fatal("ROM file not found: %s", path.c_str());
    frontend::run(play, path.c_str());
}



