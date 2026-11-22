#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <array>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace {
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

constexpr wchar_t title[] = L"New Super Mario Bros. 2 Builder";
constexpr wchar_t output_name[] = L"New-Super-Mario-Bros-2-Windows-x64";
constexpr wchar_t game_name[] = L"NewSuperMarioBros2.exe";
constexpr wchar_t location_name[] = L"game-location.txt";
constexpr wchar_t window_class[] = L"Nsmb2RomLauncher";
constexpr int browse_id = 101;
constexpr UINT_PTR build_timer = 1;
constexpr COLORREF background = RGB(22, 18, 15);
constexpr COLORREF panel = RGB(36, 29, 24);
constexpr COLORREF foreground = RGB(247, 238, 225);
constexpr COLORREF secondary = RGB(206, 189, 170);
constexpr COLORREF accent = RGB(246, 195, 104);
constexpr COLORREF error_text = RGB(255, 160, 133);

struct Language { const wchar_t *name, *code; };
constexpr Language languages[] = {
    {L"English", L"en"}, {L"French", L"fr"}, {L"German", L"de"}, {L"Italian", L"it"},
    {L"Spanish", L"es"}, {L"Dutch", L"nl"}, {L"Portuguese", L"pt"}, {L"Russian", L"ru"},
};

bool game_is_ready(const fs::path &folder) {
    if (folder.empty()) return false;
    std::error_code error;
    for (const auto *file : {game_name, L"NSMB2-EUR.cxi", L"SDL3.dll", L"shared-font.bcfnt", L"mii.romfs"}) {
        if (!fs::is_regular_file(folder / file, error)) return false;
    }
    return true;
}

fs::path read_game_location(const fs::path &file) {
    std::ifstream input(file, std::ios::binary);
    std::string path;
    if (!std::getline(input, path) || path.find('\0') != std::string::npos) return {};
    try {
        const fs::path folder(std::u8string(path.begin(), path.end()));
        return folder.is_absolute() ? folder : fs::path{};
    } catch (const fs::filesystem_error &) {
        return {};
    }
}

bool remember_game_location(const fs::path &file, const fs::path &folder) {
    auto pending = file;
    pending += L".tmp";
    const auto path = folder.u8string();
    std::ofstream output(pending, std::ios::binary | std::ios::trunc);
    output.write(reinterpret_cast<const char *>(path.data()), path.size());
    output << '\n';
    output.close();
    if (output && MoveFileExW(pending.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    std::error_code error;
    fs::remove(pending, error);
    return false;
}

fs::path find_game(const fs::path &builder_folder) {
    const fs::path candidates[] = {builder_folder, read_game_location(builder_folder / location_name),
                                  builder_folder / output_name, builder_folder.parent_path() / output_name};
    for (const auto &folder : candidates) {
        if (game_is_ready(folder)) return folder;
    }
    return {};
}

HANDLE launch_build(const fs::path &sources, const fs::path &rom, const fs::path &output,
                    const wchar_t *language, const fs::path &log_path) {
    wchar_t system[MAX_PATH]{};
    const UINT size = GetSystemDirectoryW(system, MAX_PATH);
    if (!size || size >= MAX_PATH) return nullptr;
    const auto powershell = fs::path(system) / L"WindowsPowerShell/v1.0/powershell.exe";
    const auto script = sources / L"scripts/build_game.ps1";
    const std::wstring command_prefix = L"\"" + powershell.native() +
        L"\" -NoProfile -NonInteractive -ExecutionPolicy Bypass -File \"";
    std::wstring command = command_prefix + script.native() + L"\" -Portable -Cartridge \"" + rom.native() +
        L"\" -Language " + language + L" -OutputDirectory \"" + output.native() + L"\"";

    SECURITY_ATTRIBUTES security{sizeof security, nullptr, TRUE};
    const HANDLE log = CreateFileW(log_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                                   &security, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (log == INVALID_HANDLE_VALUE) return nullptr;
    const HANDLE input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                     &security, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (input == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();
        CloseHandle(log);
        SetLastError(error);
        return nullptr;
    }
    STARTUPINFOW startup{sizeof startup};
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = input;
    startup.hStdOutput = startup.hStdError = log;
    PROCESS_INFORMATION process{};
    const BOOL success = CreateProcessW(powershell.c_str(), command.data(), nullptr, nullptr, TRUE,
                                       CREATE_NO_WINDOW, nullptr, sources.c_str(), &startup, &process);
    const DWORD error = success ? ERROR_SUCCESS : GetLastError();
    CloseHandle(input);
    CloseHandle(log);
    if (!success) {
        SetLastError(error);
        return nullptr;
    }
    CloseHandle(process.hThread);
    return process.hProcess;
}

struct Launcher {
    fs::path sources, log_path, location_file, rom, output;
    HWND window = nullptr, path = nullptr, browse = nullptr, language = nullptr, build = nullptr, status = nullptr;
    HANDLE build_process = nullptr;
    HANDLE build_log = INVALID_HANDLE_VALUE;
    std::string log_lines;
    int progress = -1;
    bool compiling = false;
    HBRUSH background_brush = CreateSolidBrush(background);
    HBRUSH panel_brush = CreateSolidBrush(panel);
    HFONT body = nullptr, heading = nullptr;
    bool status_error = false;
    const UINT dpi = GetDpiForSystem();

    ~Launcher() {
        if (build_process) CloseHandle(build_process);
        if (build_log != INVALID_HANDLE_VALUE) CloseHandle(build_log);
        if (body) DeleteObject(body);
        if (heading) DeleteObject(heading);
        DeleteObject(background_brush);
        DeleteObject(panel_brush);
    }

    int px(int value) const { return MulDiv(value, dpi, USER_DEFAULT_SCREEN_DPI); }

    HWND control(const wchar_t *kind, const wchar_t *text, DWORD style, int x, int y, int width,
                 int height, int id = 0, HFONT font = nullptr, DWORD ex_style = 0) const {
        const HWND child = CreateWindowExW(ex_style, kind, text, WS_CHILD | WS_VISIBLE | style,
            px(x), px(y), px(width), px(height), window,
            reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), GetModuleHandleW(nullptr), nullptr);
        SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(font ? font : body), TRUE);
        return child;
    }

    bool create_controls() {
        body = CreateFontW(-px(16), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                           0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        heading = CreateFontW(-px(26), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                              0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
        const BOOL dark = TRUE;
        DwmSetWindowAttribute(window, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof dark);
        DwmSetWindowAttribute(window, DWMWA_CAPTION_COLOR, &background, sizeof background);
        DwmSetWindowAttribute(window, DWMWA_TEXT_COLOR, &foreground, sizeof foreground);

        control(L"STATIC", L"Select a decrypted European ROM", SS_LEFT, 28, 26, 588, 34, 0, heading);
        control(L"STATIC", L"Europe (original release)  |  .3ds, .cci, .cxi", SS_LEFT, 29, 67, 585, 23);
        control(L"STATIC", L"ROM file", SS_LEFT, 36, 115, 505, 21);
        path = control(L"EDIT", L"", ES_READONLY | ES_AUTOHSCROLL, 36, 139, 465, 34, 0, nullptr, WS_EX_CLIENTEDGE);
        SendMessageW(path, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(px(8), px(8)));
        browse = control(L"BUTTON", L"Browse...", WS_TABSTOP | BS_OWNERDRAW, 511, 139, 105, 34, browse_id);
        control(L"STATIC", L"Game language", SS_LEFT, 36, 184, 205, 22);
        language = control(L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWNLIST,
                           36, 208, 232, 220);
        status = control(L"STATIC", L"", SS_LEFT, 28, 277, 468, 42);
        build = control(L"BUTTON", L"Build", WS_TABSTOP | BS_OWNERDRAW, 511, 273, 105, 40, IDOK);
        if (!path || !browse || !language || !status || !build) return false;

        for (const auto &entry : languages)
            SendMessageW(language, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(entry.name));
        SendMessageW(language, CB_SETCURSEL, 0, 0);
        EnableWindow(build, FALSE);
        return true;
    }

    void show_status(const wchar_t *text, bool error = false) {
        status_error = error;
        SetWindowTextW(status, text);
        InvalidateRect(status, nullptr, TRUE);
    }

    void show_progress(int percent) {
        if (percent == progress) return;
        progress = percent;
        const auto text = percent < 0 ? std::wstring(L"Build") : L"Build " + std::to_wstring(percent) + L"%";
        SetWindowTextW(build, text.c_str());
        InvalidateRect(build, nullptr, TRUE);
    }

    void read_progress() {
        if (build_log == INVALID_HANDLE_VALUE) return;
        char bytes[8192];
        DWORD count = 0;
        if (!ReadFile(build_log, bytes, sizeof bytes, &count, nullptr) || !count) return;
        log_lines.append(bytes, count);

        struct Stage { std::string_view name; const wchar_t *status; int percent; };
        static constexpr Stage stages[] = {
            {"Preparing dependencies", L"Preparing build dependencies...", 0},
            {"Extracting the ROM", L"Extracting the ROM...", 9},
            {"Recompiling ARM code", L"Recompiling ARM code...", 16},
            {"Preparing game resources", L"Preparing game resources...", 23},
            {"Compiling the game", L"Compiling the game...", 30},
            {"Running tests", L"Running tests...", 90},
            {"Writing game files", L"Writing game files beside the ROM...", 96},
        };
        constexpr std::string_view stage_prefix = "Build stage: ";
        size_t start = 0;
        for (size_t end; (end = log_lines.find('\n', start)) != std::string::npos; start = end + 1) {
            std::string_view line(log_lines.data() + start, end - start);
            if (line.ends_with('\r')) line.remove_suffix(1);
            if (line.starts_with(stage_prefix)) {
                const auto name = line.substr(stage_prefix.size());
                for (const auto &stage : stages) {
                    if (name == stage.name) {
                        compiling = name == "Compiling the game";
                        show_progress(stage.percent);
                        show_status(stage.status);
                        break;
                    }
                }
                continue;
            }
            if (!compiling || !line.starts_with('[')) continue;
            const auto slash = line.find('/');
            const auto bracket = line.find(']');
            if (slash == std::string_view::npos || bracket == std::string_view::npos || slash >= bracket) continue;
            const auto step = line.substr(bracket + 1);
            if (!step.starts_with(" Building ") && !step.starts_with(" Linking ") &&
                !step.starts_with(" Generating ")) continue;
            int done = 0, total = 0;
            const auto completed = std::from_chars(line.data() + 1, line.data() + slash, done);
            const auto planned = std::from_chars(line.data() + slash + 1, line.data() + bracket, total);
            if (completed.ec != std::errc{} || completed.ptr != line.data() + slash ||
                planned.ec != std::errc{} || planned.ptr != line.data() + bracket ||
                done < 0 || total <= 0 || done > total) continue;
            const int percent = 30 + static_cast<int>(58LL * done / total);
            if (percent > progress) show_progress(percent);
        }
        log_lines.erase(0, start);
    }

    void choose_rom() {
        ComPtr<IFileOpenDialog> dialog;
        static const COMDLG_FILTERSPEC filters[] = {
            {L"European ROMs (*.3ds, *.cci, *.cxi)", L"*.3ds;*.cci;*.cxi"}
        };
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))) ||
            FAILED(dialog->SetOptions(FOS_FORCEFILESYSTEM | FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST | FOS_DONTADDTORECENT)) ||
            FAILED(dialog->SetFileTypes(static_cast<UINT>(std::size(filters)), filters))) {
            show_status(L"Could not open the file browser.", true);
            return;
        }
        dialog->SetTitle(L"Select a decrypted European ROM");
        dialog->SetOkButtonLabel(L"Select ROM");
        const HRESULT shown = dialog->Show(window);
        if (shown == HRESULT_FROM_WIN32(ERROR_CANCELLED)) return;

        ComPtr<IShellItem> item;
        PWSTR filename = nullptr;
        if (FAILED(shown) || FAILED(dialog->GetResult(&item)) ||
            FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &filename))) {
            show_status(L"Could not read the selected file.", true);
            return;
        }
        rom = filename;
        CoTaskMemFree(filename);
        SetWindowTextW(path, rom.c_str());
        show_progress(-1);
        EnableWindow(build, FALSE);
        const auto extension = rom.extension().native();
        if (_wcsicmp(extension.c_str(), L".3ds") != 0 && _wcsicmp(extension.c_str(), L".cci") != 0 &&
            _wcsicmp(extension.c_str(), L".cxi") != 0) {
            show_status(L"Choose a .3ds, .cci, or .cxi file.", true);
            return;
        }
        output = rom.parent_path() / output_name;
        show_status(L"The build folder will be created beside the ROM.");
        EnableWindow(build, TRUE);
        SetFocus(build);
    }

    void finish_build() {
        read_progress();
        if (!build_process || WaitForSingleObject(build_process, 0) == WAIT_TIMEOUT) return;
        DWORD code = 1;
        GetExitCodeProcess(build_process, &code);
        CloseHandle(build_process);
        build_process = nullptr;
        if (build_log != INVALID_HANDLE_VALUE) {
            CloseHandle(build_log);
            build_log = INVALID_HANDLE_VALUE;
        }
        KillTimer(window, build_timer);
        EnableWindow(browse, TRUE);
        EnableWindow(language, TRUE);
        EnableWindow(build, TRUE);
        if (code == 0 && game_is_ready(output)) {
            show_progress(100);
            if (remember_game_location(location_file, output)) {
                show_status(L"Build complete. Reopen the builder to play.");
            } else {
                show_status(L"Build complete. Could not remember the game folder.");
            }
            ShellExecuteW(window, L"open", output.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        } else {
            show_progress(-1);
            show_status(L"Build failed. See build.log beside the builder for details.", true);
        }
    }

    void start() {
        if (build_process || !IsWindowEnabled(build)) return;
        std::error_code error;
        if (!fs::is_regular_file(sources / L"scripts/build_game.ps1", error)) {
            show_status(L"Build sources are missing. Extract the entire archive.", true);
            return;
        }
        const LRESULT index = SendMessageW(language, CB_GETCURSEL, 0, 0);
        const auto code = index >= 0 && index < static_cast<LRESULT>(std::size(languages)) ? languages[index].code : L"en";
        if (!SetTimer(window, build_timer, 100, nullptr)) {
            show_status(L"Could not monitor the build.", true);
            return;
        }
        build_process = launch_build(sources, rom, output, code, log_path);
        if (!build_process) {
            const DWORD launch_error = GetLastError();
            KillTimer(window, build_timer);
            show_status(launch_error == ERROR_SHARING_VIOLATION
                ? L"A build is already running from this folder."
                : L"Could not start the build. Check that the builder folder is writable.", true);
            return;
        }
        EnableWindow(browse, FALSE);
        EnableWindow(language, FALSE);
        EnableWindow(build, FALSE);
        build_log = CreateFileW(log_path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        compiling = false;
        log_lines.clear();
        show_progress(0);
        show_status(L"Preparing build dependencies...");
    }

    void draw_button(const DRAWITEMSTRUCT &item) const {
        const bool enabled = (item.itemState & ODS_DISABLED) == 0;
        const bool primary = item.CtlID == IDOK && enabled;
        const COLORREF fill = primary ? accent : enabled ? RGB(76, 59, 43) : RGB(47, 40, 34);
        const COLORREF ink = primary ? background : enabled ? foreground : secondary;
        HBRUSH brush = CreateSolidBrush(fill);
        FillRect(item.hDC, &item.rcItem, brush);
        DeleteObject(brush);
        SetBkMode(item.hDC, TRANSPARENT);
        SetTextColor(item.hDC, ink);
        const HFONT previous = static_cast<HFONT>(SelectObject(item.hDC, body));
        RECT rect = item.rcItem;
        wchar_t text[32]{};
        GetWindowTextW(item.hwndItem, text, static_cast<int>(std::size(text)));
        DrawTextW(item.hDC, text, -1, &rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(item.hDC, previous);
        if (item.itemState & ODS_FOCUS) {
            InflateRect(&rect, -px(4), -px(4));
            DrawFocusRect(item.hDC, &rect);
        }
    }
};

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    if (message == WM_NCCREATE) {
        auto *state = static_cast<Launcher *>(reinterpret_cast<CREATESTRUCTW *>(lparam)->lpCreateParams);
        state->window = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(state));
    }
    auto *state = reinterpret_cast<Launcher *>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (!state) return DefWindowProcW(window, message, wparam, lparam);
    switch (message) {
    case WM_CREATE: return state->create_controls() ? 0 : -1;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        const HDC dc = BeginPaint(window, &paint);
        FillRect(dc, &paint.rcPaint, state->background_brush);
        const RECT card{state->px(20), state->px(101), state->px(631), state->px(254)};
        FillRect(dc, &card, state->panel_brush);
        EndPaint(window, &paint);
        return 0;
    }
    case WM_CTLCOLORSTATIC: {
        const auto child = reinterpret_cast<HWND>(lparam);
        const auto dc = reinterpret_cast<HDC>(wparam);
        RECT position{};
        GetWindowRect(child, &position);
        MapWindowPoints(nullptr, window, reinterpret_cast<POINT *>(&position), 2);
        const bool in_panel = position.top >= state->px(101) && position.top < state->px(254);
        SetTextColor(dc, child == state->status && state->status_error ? error_text :
                         (in_panel || position.top < state->px(60)) ? foreground : secondary);
        SetBkColor(dc, in_panel ? panel : background);
        return reinterpret_cast<LRESULT>(in_panel ? state->panel_brush : state->background_brush);
    }
    case WM_DRAWITEM:
        state->draw_button(*reinterpret_cast<const DRAWITEMSTRUCT *>(lparam));
        return TRUE;
    case WM_COMMAND:
        if (LOWORD(wparam) == browse_id && HIWORD(wparam) == BN_CLICKED) state->choose_rom();
        if (LOWORD(wparam) == IDOK && HIWORD(wparam) == BN_CLICKED) state->start();
        return 0;
    case WM_TIMER:
        if (wparam == build_timer) state->finish_build();
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

int run_launcher(HINSTANCE instance, int show, bool open_build_menu) {
    std::array<wchar_t, 32768> executable{};
    const DWORD length = GetModuleFileNameW(nullptr, executable.data(), static_cast<DWORD>(executable.size()));
    if (!length || length >= executable.size()) return 1;
    const auto folder = fs::path(executable.data()).parent_path();
    bool game_start_failed = false;
    if (!open_build_menu) {
        const auto game = find_game(folder);
        if (!game.empty()) {
            const auto launched = ShellExecuteW(nullptr, L"open", (game / game_name).c_str(), nullptr,
                                                game.c_str(), SW_SHOWNORMAL);
            if (reinterpret_cast<INT_PTR>(launched) > 32) return 0;
            game_start_failed = true;
        }
    }
    Launcher launcher;
    launcher.sources = folder / L"source";
    launcher.log_path = folder / L"build.log";
    launcher.location_file = folder / location_name;
    WNDCLASSW registration{};
    registration.lpfnWndProc = window_proc;
    registration.hInstance = instance;
    registration.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    registration.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    registration.lpszClassName = window_class;
    if (!RegisterClassW(&registration)) return 1;
    constexpr DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT bounds{0, 0, launcher.px(650), launcher.px(337)};
    AdjustWindowRectExForDpi(&bounds, style, FALSE, 0, launcher.dpi);
    RECT screen{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &screen, 0);
    const int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
    const HWND window = CreateWindowExW(0, window_class, title, style,
        screen.left + (screen.right - screen.left - width) / 2,
        screen.top + (screen.bottom - screen.top - height) / 2, width, height,
        nullptr, nullptr, instance, &launcher);
    if (!window) return 1;
    if (game_start_failed) launcher.show_status(L"Could not start the saved game. You can build again.", true);
    ShowWindow(window, show);
    SetFocus(launcher.browse);
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(window, &message)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
    }
    return static_cast<int>(message.wParam);
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR arguments, int show) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_SYSTEM_AWARE);
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) return 1;
    const bool open_build_menu = std::wstring_view(arguments) == L"--build-menu" ||
                                 (GetKeyState(VK_SHIFT) & 0x8000) != 0;
    const int result = run_launcher(instance, show, open_build_menu);
    CoUninitialize();
    return result;
}
