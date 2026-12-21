// Empty Folder Deleter
// Copyright (C) 2026 Empty Folder Deleter contributors
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, version 3.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.
//
// A small Windows command-line tool that removes directories which are
// genuinely empty. Directories containing files, non-empty child directories,
// or reparse points are left untouched.

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr const wchar_t* kVersion = L"1.0.0";
const std::wstring kExtendedPathPrefix = L"\\\\?\\";
const std::wstring kExtendedUncPrefix = L"\\\\?\\UNC\\";

struct Config {
    bool dryRun = false;
    bool verbose = false;
    bool showHelp = false;
    bool showVersion = false;
    bool interactive = true;
    std::wstring driveArguments;
};

struct DriveInfo {
    wchar_t letter = L'\0';
    UINT type = DRIVE_UNKNOWN;
    bool ready = false;
};

struct DriveSelection {
    bool all = false;
    std::vector<wchar_t> letters;
};

struct Stats {
    unsigned long long deleted = 0;
    unsigned long long wouldDelete = 0;
    unsigned long long skippedReparsePoints = 0;
    unsigned long long errors = 0;
};

struct DirectoryFrame {
    explicit DirectoryFrame(std::wstring directoryPath)
        : path(std::move(directoryPath)) {}

    std::wstring path;
    std::vector<std::wstring> childDirectories;
    std::size_t nextChild = 0;
    bool enumerated = false;
    bool blocked = false;
};

std::wstring toLower(std::wstring value) {
    for (wchar_t& ch : value) {
        ch = static_cast<wchar_t>(std::towlower(ch));
    }
    return value;
}

std::wstring trim(std::wstring value) {
    const auto isSpace = [](wchar_t ch) {
        return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n';
    };

    while (!value.empty() && isSpace(value.front())) {
        value.erase(value.begin());
    }
    while (!value.empty() && isSpace(value.back())) {
        value.pop_back();
    }
    return value;
}

bool startsWith(const std::wstring& value, const std::wstring& prefix) {
    return value.size() >= prefix.size() &&
           value.compare(0, prefix.size(), prefix) == 0;
}

// Converts a path to the extended-length form so paths longer than MAX_PATH
// can be processed by FindFirstFileW/RemoveDirectoryW.
std::wstring toExtendedPath(const std::wstring& path) {
    if (startsWith(path, kExtendedPathPrefix)) {
        return path;
    }

    if (startsWith(path, L"\\\\")) {
        return kExtendedUncPrefix + path.substr(2);
    }

    return kExtendedPathPrefix + path;
}

std::wstring toDisplayPath(const std::wstring& path) {
    if (startsWith(path, kExtendedUncPrefix)) {
        return L"\\\\" + path.substr(kExtendedUncPrefix.size());
    }

    if (startsWith(path, kExtendedPathPrefix)) {
        return path.substr(kExtendedPathPrefix.size());
    }

    return path;
}

std::wstring joinPath(const std::wstring& directory,
                      const std::wstring& name) {
    std::wstring result = directory;
    if (result.empty() || result.back() != L'\\') {
        result.push_back(L'\\');
    }
    result += name;
    return result;
}

const wchar_t* driveTypeName(UINT type) {
    switch (type) {
        case DRIVE_REMOVABLE:
            return L"Removable";
        case DRIVE_FIXED:
            return L"Fixed";
        case DRIVE_REMOTE:
            return L"Network";
        case DRIVE_CDROM:
            return L"CD/DVD";
        case DRIVE_RAMDISK:
            return L"RAM disk";
        case DRIVE_NO_ROOT_DIR:
            return L"No root directory";
        default:
            return L"Unknown";
    }
}

bool isProcessableDriveType(UINT type) {
    return type == DRIVE_REMOVABLE ||
           type == DRIVE_FIXED ||
           type == DRIVE_REMOTE ||
           type == DRIVE_RAMDISK;
}

std::vector<DriveInfo> listDrives() {
    std::vector<DriveInfo> drives;
    const DWORD driveMask = GetLogicalDrives();

    for (int i = 0; i < 26; ++i) {
        if ((driveMask & (1u << i)) == 0) {
            continue;
        }

        DriveInfo info;
        info.letter = static_cast<wchar_t>(L'A' + i);

        std::wstring root;
        root += info.letter;
        root += L":\\";

        info.type = GetDriveTypeW(root.c_str());

        ULARGE_INTEGER freeBytesAvailable{};
        info.ready = GetDiskFreeSpaceExW(
            root.c_str(), &freeBytesAvailable, nullptr, nullptr) != FALSE;

        drives.push_back(info);
    }

    return drives;
}

DriveSelection parseDriveSelection(const std::wstring& input) {
    const std::wstring lowered = toLower(input);
    DriveSelection selection;

    // The requested interactive rule is intentionally substring-based:
    // any input containing "all" selects every drive.
    selection.all = lowered.find(L"all") != std::wstring::npos;

    std::vector<bool> seen(26, false);
    for (wchar_t ch : lowered) {
        if (ch < L'a' || ch > L'z') {
            continue;
        }

        const int index = ch - L'a';
        if (!seen[index]) {
            seen[index] = true;
            selection.letters.push_back(ch);
        }
    }

    return selection;
}

std::wstring driveRoot(wchar_t letter) {
    std::wstring root;
    root += static_cast<wchar_t>(std::towupper(letter));
    root += L":\\";
    return root;
}

std::vector<std::wstring> resolveDrives(
    const DriveSelection& selection,
    const std::vector<DriveInfo>& drives) {

    std::vector<std::wstring> roots;

    auto findDrive = [&](wchar_t lowercaseLetter) -> const DriveInfo* {
        const wchar_t upper =
            static_cast<wchar_t>(std::towupper(lowercaseLetter));

        for (const DriveInfo& drive : drives) {
            if (drive.letter == upper) {
                return &drive;
            }
        }
        return nullptr;
    };

    auto addIfUsable = [&](const DriveInfo& drive) {
        const std::wstring root = driveRoot(drive.letter);

        if (!isProcessableDriveType(drive.type)) {
            std::wcout << L"Skipping " << root << L" ("
                       << driveTypeName(drive.type)
                       << L"): this drive type is not writable.\n";
            return;
        }

        if (!drive.ready) {
            std::wcout << L"Skipping " << root
                       << L": the drive is not ready.\n";
            return;
        }

        if (std::find(roots.begin(), roots.end(), root) == roots.end()) {
            roots.push_back(root);
        }
    };

    if (selection.all) {
        for (const DriveInfo& drive : drives) {
            addIfUsable(drive);
        }
        return roots;
    }

    for (wchar_t letter : selection.letters) {
        const DriveInfo* drive = findDrive(letter);
        const std::wstring root = driveRoot(letter);

        if (drive == nullptr) {
            std::wcerr << L"Warning: " << root
                       << L" is not an available drive.\n";
            continue;
        }

        if (!isProcessableDriveType(drive->type)) {
            std::wcerr << L"Warning: " << root << L" ("
                       << driveTypeName(drive->type)
                       << L") cannot be processed.\n";
            continue;
        }

        if (!drive->ready) {
            std::wcerr << L"Warning: " << root
                       << L" is not ready.\n";
            continue;
        }

        if (std::find(roots.begin(), roots.end(), root) == roots.end()) {
            roots.push_back(root);
        }
    }

    return roots;
}

void printDriveList(const std::vector<DriveInfo>& drives) {
    std::wcout << L"Available drives:\n";

    if (drives.empty()) {
        std::wcout << L"  No logical drives were reported by Windows.\n";
        return;
    }

    for (const DriveInfo& drive : drives) {
        std::wcout << L"  " << drive.letter << L":\\  "
                   << driveTypeName(drive.type);
        if (!drive.ready) {
            std::wcout << L" (not ready)";
        }
        std::wcout << L'\n';
    }
}

std::vector<std::wstring> promptForDrives() {
    const std::vector<DriveInfo> drives = listDrives();
    printDriveList(drives);

    while (true) {
        std::wcout
            << L"\nSelect drives. Type \"all\", one letter such as \"c\", "
               L"or several letters such as \"c d\" (q to quit): ";

        std::wstring input;
        if (!std::getline(std::wcin, input)) {
            return {};
        }

        if (trim(input).empty()) {
            std::wcout << L"No input was provided. Please try again.\n";
            continue;
        }

        const std::wstring lowered = toLower(trim(input));
        if (lowered == L"q" || lowered == L"quit" || lowered == L"exit") {
            return {};
        }

        std::vector<std::wstring> roots =
            resolveDrives(parseDriveSelection(input), drives);

        if (!roots.empty()) {
            return roots;
        }

        std::wcout << L"No usable drive was selected. Please try again.\n";
    }
}

void printWindowsError(const std::wstring& action,
                       const std::wstring& path,
                       DWORD errorCode) {
    LPWSTR systemMessage = nullptr;

    const DWORD messageLength = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER |
            FORMAT_MESSAGE_FROM_SYSTEM |
            FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr,
        errorCode,
        0,
        reinterpret_cast<LPWSTR>(&systemMessage),
        0,
        nullptr);

    std::wcerr << L"[ERROR] " << action << L" failed for \""
               << toDisplayPath(path) << L"\" (error " << errorCode;

    if (messageLength > 0 && systemMessage != nullptr) {
        std::wstring message(systemMessage, messageLength);
        while (!message.empty() &&
               (message.back() == L'\r' || message.back() == L'\n' ||
                message.back() == L' ')) {
            message.pop_back();
        }
        std::wcerr << L": " << message;
    }

    std::wcerr << L")\n";

    if (systemMessage != nullptr) {
        LocalFree(systemMessage);
    }
}

// Processes a drive root using iterative post-order traversal. A directory is
// removed only after all of its removable child directories have been removed
// and only when Windows confirms that it is empty.
bool processDriveTree(const std::wstring& root,
                      const Config& config,
                      Stats& stats) {
    std::vector<DirectoryFrame> stack;
    stack.emplace_back(toExtendedPath(root));

    while (!stack.empty()) {
        DirectoryFrame& frame = stack.back();

        if (!frame.enumerated) {
            frame.enumerated = true;

            const std::wstring searchPattern =
                joinPath(frame.path, L"*");

            WIN32_FIND_DATAW entry{};
            HANDLE findHandle =
                FindFirstFileW(searchPattern.c_str(), &entry);

            if (findHandle == INVALID_HANDLE_VALUE) {
                const DWORD error = GetLastError();

                if (error != ERROR_FILE_NOT_FOUND &&
                    error != ERROR_PATH_NOT_FOUND) {
                    ++stats.errors;
                    printWindowsError(
                        L"Enumerating directory", frame.path, error);
                }

                frame.blocked = true;
            } else {
                do {
                    if (std::wcscmp(entry.cFileName, L".") == 0 ||
                        std::wcscmp(entry.cFileName, L"..") == 0) {
                        continue;
                    }

                    const std::wstring childPath =
                        joinPath(frame.path, entry.cFileName);
                    const DWORD attributes = entry.dwFileAttributes;

                    if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
                        // Never delete symlinks, junctions, or cloud
                        // placeholder links. Removing a link must not be
                        // confused with removing the linked directory.
                        ++stats.skippedReparsePoints;
                        frame.blocked = true;

                        if (config.verbose) {
                            std::wcout
                                << L"[SKIPPED LINK] "
                                << toDisplayPath(childPath) << L'\n';
                        }
                    } else if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                        frame.childDirectories.push_back(childPath);
                    } else {
                        // Any file means this directory is not empty and must
                        // not be removed during this run.
                        frame.blocked = true;
                    }
                } while (FindNextFileW(findHandle, &entry));

                const DWORD error = GetLastError();
                if (error != ERROR_NO_MORE_FILES) {
                    ++stats.errors;
                    printWindowsError(
                        L"Enumerating directory", frame.path, error);
                    frame.blocked = true;
                }

                FindClose(findHandle);
            }
        }

        if (frame.nextChild < frame.childDirectories.size()) {
            const std::wstring child =
                frame.childDirectories[frame.nextChild++];
            stack.emplace_back(child);
            continue;
        }

        const bool isDriveRoot = stack.size() == 1;
        bool removable = !frame.blocked && !isDriveRoot;

        if (removable) {
            const std::wstring displayPath = toDisplayPath(frame.path);

            if (config.dryRun) {
                ++stats.wouldDelete;
                if (config.verbose) {
                    std::wcout << L"[DRY RUN] Would remove: "
                               << displayPath << L'\n';
                }
            } else if (RemoveDirectoryW(frame.path.c_str())) {
                ++stats.deleted;
                if (config.verbose) {
                    std::wcout << L"[DELETED] " << displayPath << L'\n';
                }
            } else {
                const DWORD error = GetLastError();
                removable = false;

                if (error == ERROR_DIR_NOT_EMPTY ||
                    error == ERROR_FILE_NOT_FOUND ||
                    error == ERROR_PATH_NOT_FOUND) {
                    // Another process may have changed the directory while
                    // it was being processed. This is not a tool failure.
                    if (config.verbose && error == ERROR_DIR_NOT_EMPTY) {
                        std::wcout << L"[KEPT] Directory is not empty: "
                                   << displayPath << L'\n';
                    }
                } else {
                    ++stats.errors;
                    printWindowsError(
                        L"Removing directory", frame.path, error);
                }
            }
        }

        stack.pop_back();

        if (!stack.empty() && !removable) {
            stack.back().blocked = true;
        }
    }

    return stats.errors == 0;
}

bool processDrive(const std::wstring& root, const Config& config) {
    std::wcout << L"\nProcessing " << root;
    if (config.dryRun) {
        std::wcout << L" (dry run)";
    }
    std::wcout << L'\n';

    Stats stats;
    const bool success = processDriveTree(root, config, stats);

    if (config.dryRun) {
        std::wcout << L"Empty directories that would be removed: "
                   << stats.wouldDelete << L'\n';
    } else {
        std::wcout << L"Empty directories removed: "
                   << stats.deleted << L'\n';
    }

    if (stats.skippedReparsePoints > 0) {
        std::wcout << L"Reparse points skipped: "
                   << stats.skippedReparsePoints << L'\n';
    }

    if (stats.errors > 0) {
        std::wcout << L"Errors encountered: " << stats.errors << L'\n';
    }

    return success;
}

void printHelp() {
    std::wcout
        << L"Empty Folder Deleter " << kVersion << L"\n\n"
        << L"Recursively removes empty directories from selected Windows "
           L"drives.\n\n"
        << L"Usage:\n"
        << L"  empty_folder_deleter.exe\n"
        << L"  empty_folder_deleter.exe all [options]\n"
        << L"  empty_folder_deleter.exe c [d ...] [options]\n\n"
        << L"Drive selection:\n"
        << L"  all       Process every ready writable drive.\n"
        << L"  c, d, ... Process the selected drive letters. In interactive "
           L"mode, any\n"
        << L"            input containing \"all\" selects all drives, and any "
           L"input\n"
        << L"            containing a letter such as \"c\" selects that "
           L"drive.\n\n"
        << L"Options:\n"
        << L"  -n, --dry-run   Report what would be removed without deleting.\n"
        << L"  -v, --verbose   Print each processed directory.\n"
        << L"  -h, --help      Show this help message.\n"
        << L"      --version   Show the version.\n\n"
        << L"Examples:\n"
        << L"  empty_folder_deleter.exe\n"
        << L"  empty_folder_deleter.exe all --dry-run\n"
        << L"  empty_folder_deleter.exe c d --verbose\n";
}

bool parseArguments(int argc, wchar_t** argv, Config& config) {
    std::vector<std::wstring> positional;

    for (int i = 1; i < argc; ++i) {
        const std::wstring argument = argv[i];
        const std::wstring lowered = toLower(argument);

        if (lowered == L"-h" || lowered == L"--help" ||
            lowered == L"/?") {
            config.showHelp = true;
        } else if (lowered == L"--version") {
            config.showVersion = true;
        } else if (lowered == L"-n" || lowered == L"--dry-run") {
            config.dryRun = true;
        } else if (lowered == L"-v" || lowered == L"--verbose") {
            config.verbose = true;
        } else if (!argument.empty() && argument.front() == L'-') {
            std::wcerr << L"Unknown option: " << argument << L'\n';
            return false;
        } else {
            positional.push_back(argument);
        }
    }

    for (std::size_t i = 0; i < positional.size(); ++i) {
        if (i > 0) {
            config.driveArguments += L' ';
        }
        config.driveArguments += positional[i];
    }

    config.interactive = config.driveArguments.empty();
    return true;
}

void pauseBeforeExit(const Config& config) {
    if (!config.interactive) {
        return;
    }

    std::wcout << L"\nPress Enter to exit...";
    std::wstring dummy;
    std::getline(std::wcin, dummy);
}

}  // namespace

int main() {
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv == nullptr) {
        std::wcerr << L"Failed to read command-line arguments.\n";
        return 1;
    }

    Config config;
    const bool argumentsValid = parseArguments(argc, argv, config);
    LocalFree(argv);

    if (!argumentsValid) {
        printHelp();
        return 2;
    }

    if (config.showHelp) {
        printHelp();
        return 0;
    }

    if (config.showVersion) {
        std::wcout << kVersion << L'\n';
        return 0;
    }

    // A dry run is most useful when it lists the candidate directories.
    if (config.dryRun) {
        config.verbose = true;
    }

    std::vector<std::wstring> roots;

    if (!config.interactive) {
        const std::vector<DriveInfo> drives = listDrives();
        roots = resolveDrives(
            parseDriveSelection(config.driveArguments), drives);

        if (roots.empty()) {
            std::wcerr
                << L"No usable drive was selected. Use --help for usage.\n";
            return 2;
        }
    } else {
        roots = promptForDrives();
        if (roots.empty()) {
            std::wcout << L"No drives selected. Exiting without changes.\n";
            pauseBeforeExit(config);
            return 0;
        }
    }

    if (!config.dryRun) {
        std::wcout
            << L"\nRemoving empty directories from:\n";
        for (const std::wstring& root : roots) {
            std::wcout << L"  " << root << L'\n';
        }
        std::wcout
            << L"Directories containing files, non-empty child folders, "
               L"or reparse points will be kept.\n";
    }

    bool allDrivesSucceeded = true;
    for (const std::wstring& root : roots) {
        if (!processDrive(root, config)) {
            allDrivesSucceeded = false;
        }
    }

    std::wcout << L"\nDone.\n";
    pauseBeforeExit(config);

    return allDrivesSucceeded ? 0 : 1;
}
