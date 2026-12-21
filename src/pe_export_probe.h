#pragma once
// Loader-lock-safe PE Export Directory probe using CreateFileMappingA / MapViewOfFile.
// Never executes DllMain or triggers LoadLibrary dependency resolution.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <cstdint>
#include <cstring>

namespace refix::pe {

inline const void* RvaToPtr(const uint8_t* base, DWORD baseSize, const IMAGE_NT_HEADERS* nt, DWORD rva) {
    if (!rva) return nullptr;
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    const WORD numSec = nt->FileHeader.NumberOfSections;
    const uint8_t* secEnd = reinterpret_cast<const uint8_t*>(sec + numSec);
    if (reinterpret_cast<const uint8_t*>(sec) < base || secEnd > base + baseSize) return nullptr;
    for (WORD i = 0; i < numSec; ++i) {
        DWORD secVa = sec[i].VirtualAddress;
        DWORD secSpan = sec[i].Misc.VirtualSize ? sec[i].Misc.VirtualSize : sec[i].SizeOfRawData;
        if (rva >= secVa && (rva - secVa) < secSpan) {
            DWORD delta = rva - secVa;
            if (delta >= sec[i].SizeOfRawData) return nullptr;
            if (sec[i].PointerToRawData >= baseSize || delta >= (baseSize - sec[i].PointerToRawData)) return nullptr;
            DWORD fileOff = sec[i].PointerToRawData + delta;
            return base + fileOff;
        }
    }
    if (rva < nt->OptionalHeader.SizeOfHeaders && rva < baseSize) {
        return base + rva;
    }
    return nullptr;
}

// Returns true if the PE file at `path` contains an export named `exportName`.
// Sets `outLoaded` to true if the file could be opened and parsed as a valid PE.
inline bool FileHasExportA(const char* path, const char* exportName, bool* outValidPe = nullptr) {
    if (outValidPe) *outValidPe = false;
    if (!path || !path[0] || !exportName || !exportName[0]) return false;

    HANDLE hFile = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;

    LARGE_INTEGER li{};
    if (!GetFileSizeEx(hFile, &li) || li.QuadPart < (LONGLONG)sizeof(IMAGE_DOS_HEADER) || li.QuadPart > 256LL * 1024 * 1024) {
        CloseHandle(hFile);
        return false;
    }
    const DWORD fileSize = static_cast<DWORD>(li.QuadPart);
    HANDLE hMap = CreateFileMappingA(hFile, nullptr, PAGE_READONLY, 0, 0, nullptr);
    if (!hMap) {
        CloseHandle(hFile);
        return false;
    }
    const auto* base = static_cast<const uint8_t*>(MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, 0));
    bool found = false;
    if (base) {
        const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic == IMAGE_DOS_SIGNATURE && dos->e_lfanew > 0 &&
            (DWORD)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS32) <= fileSize) {
            const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
            if (nt->Signature == IMAGE_NT_SIGNATURE) {
                if (outValidPe) *outValidPe = true;
                DWORD expRva = 0;
                DWORD expSize = 0;
                if (nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC &&
                    (DWORD)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS64) <= fileSize) {
                    const auto* nt64 = reinterpret_cast<const IMAGE_NT_HEADERS64*>(nt);
                    expRva = nt64->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress;
                    expSize = nt64->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].Size;
                } else if (nt->OptionalHeader.Magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC) {
                    const auto* nt32 = reinterpret_cast<const IMAGE_NT_HEADERS32*>(nt);
                    expRva = nt32->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress;
                    expSize = nt32->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].Size;
                }
                if (expRva && expSize >= sizeof(IMAGE_EXPORT_DIRECTORY)) {
                    const auto* exp = static_cast<const IMAGE_EXPORT_DIRECTORY*>(RvaToPtr(base, fileSize, nt, expRva));
                    if (exp && reinterpret_cast<const uint8_t*>(exp) + sizeof(IMAGE_EXPORT_DIRECTORY) <= base + fileSize &&
                        exp->NumberOfNames > 0 && exp->NumberOfNames < 65536) {
                        const auto* names = static_cast<const DWORD*>(RvaToPtr(base, fileSize, nt, exp->AddressOfNames));
                        if (names) {
                            const size_t targetLen = std::strlen(exportName);
                            for (DWORD i = 0; i < exp->NumberOfNames; ++i) {
                                // Bounds check names array element
                                if ((const uint8_t*)(names + i + 1) > base + fileSize) break;
                                const char* name = static_cast<const char*>(RvaToPtr(base, fileSize, nt, names[i]));
                                if (!name) continue;
                                const size_t maxRem = static_cast<size_t>((base + fileSize) - reinterpret_cast<const uint8_t*>(name));
                                if (maxRem > targetLen && std::memcmp(name, exportName, targetLen) == 0 && name[targetLen] == '\0') {
                                    found = true;
                                    break;
                                }
                            }
                        }
                    }
                }
            }
        }
        UnmapViewOfFile(base);
    }
    CloseHandle(hMap);
    CloseHandle(hFile);
    return found;
}

inline bool IsGenuineEosSdkA(const char* path) {
    bool validPe = false;
    bool hasReFix = FileHasExportA(path, "ReFix", &validPe);
    if (!validPe || hasReFix) return false;
    return FileHasExportA(path, "EOS_Initialize", nullptr);
}

} // namespace refix::pe
