#include "process.hpp"
#include <stdexcept>
namespace fs = std::filesystem;
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
static std::wstring quote(const std::wstring &a) {
    std::wstring r = L"\"";
    size_t slash = 0;
    for (wchar_t c : a) {
        if (c == L'\\') {
            ++slash;
            continue;
        }
        if (c == L'\"') {
            r.append(slash * 2 + 1, L'\\');
            r += c;
        } else {
            r.append(slash, L'\\');
            r += c;
        }
        slash = 0;
    }
    r.append(slash * 2, L'\\');
    r += L'\"';
    return r;
}
Process::~Process() {
    if (handle)
        CloseHandle(static_cast<HANDLE>(handle));
}
bool Process::active() const {
    return handle != nullptr;
}
bool Process::start(const fs::path &program, const std::vector<std::string> &args, const fs::path &cwd,
                    const fs::path &log, std::string &error) {
    if (active())
        return false;
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE f = CreateFileW(log.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        error = "Cannot create log (error " + std::to_string(GetLastError()) + ")";
        return false;
    }
    HANDLE in =
        CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    if (in == INVALID_HANDLE_VALUE) {
        CloseHandle(f);
        error = "Cannot open NUL";
        return false;
    }
    std::wstring cmd = quote(program.wstring());
    for (const auto &a : args) {
        cmd += L" ";
        cmd += quote(fs::u8path(a).wstring());
    }
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = f;
    si.hStdError = f;
    si.hStdInput = in;
    PROCESS_INFORMATION pi{};
    // Explicit path for runner; bare program (py.exe) resolved using Windows search path.
    BOOL ok = CreateProcessW(program.has_parent_path() ? program.c_str() : nullptr, cmd.data(), nullptr,
                             nullptr, TRUE, CREATE_NO_WINDOW, nullptr, cwd.c_str(), &si, &pi);
    DWORD e = GetLastError();
    CloseHandle(f);
    CloseHandle(in);
    if (!ok) {
        error = "Cannot start process (Windows error " + std::to_string(e) + ")";
        return false;
    }
    CloseHandle(pi.hThread);
    handle = pi.hProcess;
    return true;
}
bool Process::poll(int &code) {
    if (!active())
        return false;
    if (WaitForSingleObject(static_cast<HANDLE>(handle), 0) == WAIT_TIMEOUT)
        return false;
    DWORD ec = 1;
    GetExitCodeProcess(static_cast<HANDLE>(handle), &ec);
    CloseHandle(static_cast<HANDLE>(handle));
    handle = nullptr;
    code = static_cast<int>(ec);
    return true;
}
void open_local(const fs::path &p) {
    auto r = ShellExecuteW(nullptr, L"open", p.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(r) <= 32)
        throw std::runtime_error("Cannot open file/folder; check Windows association.");
}
fs::path executable_path() {
    std::wstring p(32768, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, p.data(), static_cast<DWORD>(p.size()));
    if (!n || n >= p.size())
        throw std::runtime_error("Cannot resolve executable path");
    p.resize(n);
    return p;
}
#else
#include <fcntl.h>
#include <unistd.h>
#include <sys/wait.h>
Process::~Process() = default;
bool Process::active() const {
    return pid > 0;
}
bool Process::start(const fs::path &program, const std::vector<std::string> &args, const fs::path &cwd,
                    const fs::path &log, std::string &error) {
    if (active())
        return false;
    int fd = open(log.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) {
        error = "Cannot open log";
        return false;
    }
    pid = fork();
    if (pid == 0) {
        if (chdir(cwd.c_str()))
            _exit(126);
        dup2(fd, STDOUT_FILENO);
        dup2(fd, STDERR_FILENO);
        close(fd);
        int in = open("/dev/null", O_RDONLY);
        if (in >= 0) {
            dup2(in, STDIN_FILENO);
            close(in);
        }
        std::vector<std::string> a{program.string()};
        a.insert(a.end(), args.begin(), args.end());
        std::vector<char *> v;
        for (auto &s : a)
            v.push_back(s.data());
        v.push_back(nullptr);
        execvp(v[0], v.data());
        _exit(127);
    }
    close(fd);
    if (pid < 0) {
        error = "fork failed";
        return false;
    }
    return true;
}
bool Process::poll(int &code) {
    if (!active())
        return false;
    int s = 0;
    int r = waitpid(pid, &s, WNOHANG);
    if (r == 0)
        return false;
    pid = -1;
    code = r < 0 ? -1 : WIFEXITED(s) ? WEXITSTATUS(s) : 128;
    return true;
}
void open_local(const fs::path &p) {
    if (fork() == 0) {
        execlp("xdg-open", "xdg-open", p.c_str(), (char *)nullptr);
        _exit(127);
    }
}
fs::path executable_path() {
    return fs::read_symlink("/proc/self/exe");
}
#endif
