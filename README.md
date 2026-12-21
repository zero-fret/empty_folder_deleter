# Empty Folder Deleter

A standalone Windows command-line tool that recursively removes empty folders from one or more selected drives.

The executable is statically linked, so it does not require MinGW or Visual C++ runtime DLLs on the target machine.

> **Warning:** Deletion is permanent and does not use the Recycle Bin. Run with `--dry-run` first to preview the directories that will be removed.

## Features

- Interactive drive selection when started without arguments.
- Process every ready writable drive with `all`.
- Process one or more selected drives, such as `c` or `c d`.
- Recursively removes nested folders that become empty after their empty children are removed.
- Leaves folders containing files or non-empty subfolders untouched.
- Never deletes the selected drive's root directory.
- Skips symbolic links, junctions, and other reparse points.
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
| `-v`, `--verbose` | Print each deleted or skipped directory. |
| `-h`, `--help` | Show help. |
| `--version` | Show the version. |

## How it works

For each selected drive, the tool performs a post-order directory traversal:

1. Files and reparse points mark their parent directory as non-removable.
2. Child directories are processed before their parent.
3. A directory is removed only when Windows confirms that it is empty.
4. If a folder contains a file, a non-empty child, a link, or an item that could not be enumerated, it is retained.
5. The drive root itself is never removed.

Using the operating system's empty-directory removal operation provides an additional safety check: a directory that gains a file during scanning cannot be removed as though it were empty.

## Exit codes

| Code | Meaning |
| --- | --- |
| `0` | The operation completed, was cancelled, or ran in dry-run mode. |
| `1` | One or more directories could not be enumerated or removed. |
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
