# Empty Folder Deleter

A standalone Windows command-line tool that recursively removes empty folders from one or more selected drives.

The executable is statically linked, so it does not require MinGW or Visual C++ runtime DLLs on the target machine.

> **Warning:** Deletion is permanent and does not use the Recycle Bin. Run with `--dry-run` first to preview the directories that will be removed.

## Features

- Interactive drive selection when started without arguments.
- Process every ready writable drive with `all`.
- Process one or more selected drives, such as `c` or `c d`.
- Recursively removes directories that are empty when inspected.
- Never attempts to delete a parent directory that contains child folders; only the empty leaf folders inside it are removed.
- Leaves folders containing files, subfolders, or reparse points untouched.
- Skips symbolic links, junctions, and other reparse points.
- Gracefully skips protected or in-use directories instead of treating them as fatal errors.
- Supports long Windows paths.
- Includes dry-run and verbose output modes.
- Returns useful exit codes for scripts and scheduled tasks.

## Requirements

- Windows 10 or later
- A normal user account is sufficient for folders you have permission to delete. Some system folders may require an elevated terminal.

## Usage

### Interactive mode

Double-click `empty_folder_deleter.exe` or run it from a terminal without arguments:

```powershell
.\empty_folder_deleter.exe
```

At the drive prompt:

- Type `all` to process all available writable drives.
- Type `c` to process `C:\`.
- Type `c d` to process both `C:\` and `D:\`.
- Type `q` to quit.

Drive matching is substring-based as requested: if the input contains `all`, all eligible drives are selected; if it contains a letter such as `c`, that drive is selected. The selected roots are listed before processing begins.

### Command-line mode

```powershell
# Show what would be removed from C:\ without deleting anything
.\empty_folder_deleter.exe c --dry-run

# Process all eligible drives
.\empty_folder_deleter.exe all

# Process C:\ and D:\ and print every deleted folder
.\empty_folder_deleter.exe c d --verbose
```

### Options

| Option | Description |
| --- | --- |
| `-n`, `--dry-run` | Print folders that would be removed without deleting them. |
| `-v`, `--verbose` | Print each deleted, kept, or skipped directory. |
| `-h`, `--help` | Show help. |
| `--version` | Show the version. |

## How it works

For each selected drive, the tool walks the directory tree and inspects every directory:

1. A directory is considered empty only when it contains no entries.
2. Directories containing files, subfolders, or reparse points are never passed to the delete operation.
3. Empty child directories inside a non-empty parent are still removed, but the parent itself is kept.
4. Symbolic links, junctions, and other reparse points are skipped and never traversed.
5. Protected or in-use directories are skipped and reported in the summary.
6. The drive root itself is never removed.

Using the operating system's empty-directory removal operation provides an additional safety check: a directory that gains a file between inspection and removal cannot be removed as though it were empty.

Because parent directories are not re-evaluated after their empty children are removed, a tree such as `parent\empty-child` leaves `parent` in place and removes only `empty-child`. Run the tool again if you also want to remove newly emptied parents.

## Exit codes

| Code | Meaning |
| --- | --- |
| `0` | The operation completed, was cancelled, or ran in dry-run mode. Protected or in-use directories may have been skipped. |
| `1` | An unexpected directory enumeration or removal error occurred. |
| `2` | Invalid arguments or no usable drive was selected. |

## Building from source

### With the included PowerShell script

```powershell
.\build.ps1
```

The executable is written to:

```text
build\empty_folder_deleter.exe
```

### With g++

```powershell
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic `
    -static -static-libgcc -static-libstdc++ `
    src\empty_folder_deleter.cpp `
    -o build\empty_folder_deleter.exe `
    -lshell32
```

### With CMake

```powershell
cmake -S . -B build
cmake --build build --config Release
```

## Project layout

```text
empty_folder_deleter/
├── src/
│   └── empty_folder_deleter.cpp
├── build.ps1
├── CMakeLists.txt
├── .gitignore
├── LICENSE
└── README.md
```

## License

This project is licensed under the GNU General Public License v3.0. See [LICENSE](LICENSE) for the full license text.
