// SimpleAVShow.exe in the root of the portable ZIP: starts bin\simpleavshow.exe with the same arguments.
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
#include <string>

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR arguments, int) {
    std::wstring path(32768, L'\0');
    path.resize(GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    path.resize(path.find_last_of(L'\\') + 1);
    path += L"bin\\simpleavshow.exe";
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        // Opening the program inside the ZIP makes Explorer unpack this one file on its own.
        MessageBoxW(nullptr, L"SimpleAVShow needs the other files from its ZIP.\n\n"
            L"Right-click the ZIP, choose \"Extract All\u2026\", then start SimpleAVShow from the extracted folder.",
            L"SimpleAVShow", MB_OK | MB_ICONINFORMATION);
        return 1;
    }
    std::wstring command = L"\"" + path + L"\" " + arguments;
    STARTUPINFOW startup{}; startup.cb = sizeof startup;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(path.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &process)) {
        const DWORD error = GetLastError();
        const std::wstring text = L"Windows could not start " + path + L" (error " + std::to_wstring(error) + L").";
        MessageBoxW(nullptr, text.c_str(), L"SimpleAVShow", MB_OK | MB_ICONERROR);
        return 1;
    }
    AllowSetForegroundWindow(process.dwProcessId);
    CloseHandle(process.hThread); CloseHandle(process.hProcess);
    return 0;
}
