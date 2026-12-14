#pragma once
// Included by main.cpp after the platform headers. Avoid machine names and account identifiers.
#ifdef _WIN32
static string machine_value(const char *key, const char *field) {
    char buf[512] = {};
    DWORD size = sizeof(buf);
    return RegGetValueA(HKEY_LOCAL_MACHINE, key, field, RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS
               ? buf
               : "unknown";
}
#endif
static void machine_info(std::ostream &f) {
#ifdef _WIN32
    const char *ver = "SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion";
    f << "os=Windows x64\nedition=" << machine_value(ver, "EditionID")
      << "\nos_build=" << machine_value(ver, "CurrentBuildNumber")
      << "\nos_release=" << machine_value(ver, "DisplayVersion") << "\nprocessor="
      << machine_value("HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", "ProcessorNameString") << '\n';
    DWORD bytes = 0;
    GetLogicalProcessorInformation(nullptr, &bytes);
    std::vector<SYSTEM_LOGICAL_PROCESSOR_INFORMATION> cpu(bytes /
                                                          sizeof(SYSTEM_LOGICAL_PROCESSOR_INFORMATION));
    if (bytes && GetLogicalProcessorInformation(cpu.data(), &bytes)) {
        int count = 0;
        for (auto &info : cpu)
            if (info.Relationship == RelationProcessorCore)
                ++count;
        f << "physical_cores=" << count << '\n';
    }
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof(m);
    if (GlobalMemoryStatusEx(&m))
        f << "physical_ram_bytes=" << m.ullTotalPhys << '\n';
#else
    struct utsname u{};
    if (!uname(&u))
        f << "os=" << u.sysname << ' ' << u.release << "\narch=" << u.machine << '\n';
    std::ifstream cpu("/proc/cpuinfo");
    string line;
    while (std::getline(cpu, line))
        if (line.find("model name") == 0) {
            f << "processor=" << line.substr(line.find(':') + 1) << '\n';
            break;
        }
    f << "physical_ram_bytes=" << static_cast<uint64_t>(sysconf(_SC_PHYS_PAGES)) * sysconf(_SC_PAGESIZE)
      << '\n';
#endif
#ifdef _MSC_VER
    f << "compiler=MSVC " << _MSC_FULL_VER << '\n';
#else
    f << "compiler=" << __VERSION__ << '\n';
#endif
}
