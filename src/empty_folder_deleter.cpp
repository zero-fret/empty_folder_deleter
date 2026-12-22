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

constexpr const wchar_t* kVersion = L"1.1.0";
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
    unsigned long long skippedProtected = 0;
    unsigned long long errors = 0;
};

enum class DirectoryState {
    Empty,
    NonEmpty,
    Skipped,
    Error,
};

struct DirectoryContents {
    DirectoryState state = DirectoryState::Empty;
    std::vector<std::wstring> childDirectories;
};

bool isAccessOrSharingError(DWORD error) {
    return error == ERROR_ACCESS_DENIED ||
           error == ERROR_SHARING_VIOLATION ||
           error == ERROR_LOCK_VIOLATION;
}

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

DirectoryContents inspectDirectory(const std::wstring& path,
                                   const Config& config,
                                   Stats& stats) {
    DirectoryContents contents;
    const std::wstring searchPattern = joinPath(path, L"*");

    WIN32_FIND_DATAW entry{};
    HANDLE findHandle = FindFirstFileW(searchPattern.c_str(), &entry);

    if (findHandle == INVALID_HANDLE_VALUE) {
        const DWORD error = GetLastError();

        // Windows reports ERROR_FILE_NOT_FOUND when a wildcard query matches
        // no entries. For a directory that means it is empty.
        if (error == ERROR_FILE_NOT_FOUND ||
            error == ERROR_PATH_NOT_FOUND) {
            contents.state = DirectoryState::Empty;
        } else if (isAccessOrSharingError(error)) {
            contents.state = DirectoryState::Skipped;
            ++stats.skippedProtected;

            if (config.verbose) {
                std::wcout << L"[SKIPPED] Cannot inspect: "
                           << toDisplayPath(path) << L'\n';
            }
        } else {
            contents.state = DirectoryState::Error;
            ++stats.errors;
            printWindowsError(L"Enumerating directory", path, error);
        }

        return contents;
    }

    bool sawEntry = false;

    do {
        if (std::wcscmp(entry.cFileName, L".") == 0 ||
            std::wcscmp(entry.cFileName, L"..") == 0) {
            continue;
        }

        sawEntry = true;

        const std::wstring childPath =
            joinPath(path, entry.cFileName);
        const DWORD attributes = entry.dwFileAttributes;

        if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
            // Never delete or traverse symlinks, junctions, or cloud
            // placeholder links.
            ++stats.skippedReparsePoints;

            if (config.verbose) {
                std::wcout << L"[SKIPPED LINK] "
                           << toDisplayPath(childPath) << L'\n';
            }
        } else if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            contents.childDirectories.push_back(childPath);
        }
    } while (FindNextFileW(findHandle, &entry));

    const DWORD error = GetLastError();
    FindClose(findHandle);

    if (sawEntry) {
        contents.state = DirectoryState::NonEmpty;
        return contents;
    }

    if (error != ERROR_NO_MORE_FILES) {
        if (isAccessOrSharingError(error)) {
            contents.state = DirectoryState::Skipped;
            ++stats.skippedProtected;

            if (config.verbose) {
                std::wcout << L"[SKIPPED] Cannot inspect: "
                           << toDisplayPath(path) << L'\n';
            }
        } else {
            contents.state = DirectoryState::Error;
            ++stats.errors;
            printWindowsError(L"Enumerating directory", path, error);
        }

        return contents;
    }

    // The handle was valid but no entries were returned.
    contents.state = DirectoryState::Empty;
    return contents;
}

// Processes a drive using a non-cascading traversal. A directory is removed
// only when it is empty at the time it is inspected. Parent directories that
// contain child directories are kept, even if some empty children are removed
// first.
bool processDriveTree(const std::wstring& root,
                      const Config& config,
                      Stats& stats) {
    const std::wstring extendedRoot = toExtendedPath(root);
    std::vector<std::wstring> pending;
    pending.push_back(extendedRoot);

    while (!pending.empty()) {
        std::wstring path = std::move(pending.back());
        pending.pop_back();

        DirectoryContents contents = inspectDirectory(path, config, stats);

        if (contents.state == DirectoryState::NonEmpty) {
            // Never attempt to delete a directory that contains anything.
            // Still visit child directories to find empty descendants.
            for (const std::wstring& child : contents.childDirectories) {
                pending.push_back(child);
            }
            continue;
        }

        if (contents.state != DirectoryState::Empty) {
            continue;
        }

        // The drive root itself is never removed, even if it has no entries.
        if (path == extendedRoot) {
            continue;
        }

        const std::wstring displayPath = toDisplayPath(path);

        if (config.dryRun) {
            ++stats.wouldDelete;
            if (config.verbose) {
                std::wcout << L"[DRY RUN] Would remove: "
                           << displayPath << L'\n';
            }
            continue;
        }

        if (RemoveDirectoryW(path.c_str())) {
            ++stats.deleted;
            if (config.verbose) {
                std::wcout << L"[DELETED] " << displayPath << L'\n';
            }
            continue;
        }

        const DWORD error = GetLastError();

        if (error == ERROR_DIR_NOT_EMPTY) {
            // Something was created in the directory after inspection.
            // Leave it alone; this is not an error.
            if (config.verbose) {
                std::wcout << L"[KEPT] Directory became non-empty: "
                           << displayPath << L'\n';
            }
        } else if (error == ERROR_FILE_NOT_FOUND ||
                   error == ERROR_PATH_NOT_FOUND) {
            // The directory disappeared after inspection.
            continue;
        } else if (isAccessOrSharingError(error)) {
            ++stats.skippedProtected;
            if (config.verbose) {
                std::wcout << L"[SKIPPED] Cannot remove: "
                           << displayPath << L'\n';
            }
        } else {
            ++stats.errors;
            printWindowsError(L"Removing directory", path, error);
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

    if (stats.skippedProtected > 0) {
        std::wcout << L"Protected or in-use directories skipped: "
                   << stats.skippedProtected << L'\n';
    }

    if (stats.errors > 0) {
        std::wcout << L"Errors encountered: " << stats.errors << L'\n';
    }

    return success;
}

void printHelp() {
    std::wcout
        << L"Empty Folder Deleter " << kVersion << L"\n\n"
        << L"Recursively removes directories that are empty when inspected "
           L"from selected\nWindows drives. Parent directories that contain "
           L"children are kept.\n\n"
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
        << L"  -v, --verbose   Print each inspected or skipped directory.\n"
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
            << L"Directories containing files, child folders, or reparse "
               L"points will be kept.\n";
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
