"""Files and folders on the SD card (MicroPython's os).

The SD card is mounted at /sdcard and is the current directory when an app
starts, so open("log.txt", "a") and open("/sdcard/log.txt", "a") are the same
file. open() itself is a builtin:

    with open("/sdcard/scores.txt", "a") as f:
        f.write("42\\n")
"""

sep: str = "/"


def listdir(path: str = ".") -> list:
    """Names in a folder."""


def ilistdir(path: str = "."):
    """(name, type, inode[, size]) for each entry; type 0x4000 = folder, 0x8000 = file."""


def mkdir(path: str) -> None:
    """Make a folder (OSError if it exists)."""


def rmdir(path: str) -> None:
    """Remove an empty folder."""


def remove(path: str) -> None:
    """Delete a file."""


def rename(old: str, new: str) -> None:
    """Rename or move a file or folder."""


def stat(path: str) -> tuple:
    """(mode, ino, dev, nlink, uid, gid, size, atime, mtime, ctime); size is [6].
    OSError if it doesn't exist."""


def getcwd() -> str:
    """The current folder (/sdcard when the app starts)."""


def chdir(path: str) -> None:
    """Change the current folder."""
