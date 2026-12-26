// License: GPLv3 Copyright: 2026, Bitaskáld

//go:build windows

package utils

// Windows has no system calls relative to a directory handle: these work on
// the directory's path, which os.File remembers.

import (
	"errors"
	"fmt"
	"io/fs"
	"os"
	"path/filepath"

	"golang.org/x/sys/windows"
)

var _ = fmt.Print

// file_ident identifies a file by its volume and its index on the volume,
// which together are unique while the file exists. A file that cannot be
// opened is identified by its path.
type file_ident struct {
	volume          uint32
	index_high, low uint32
	path            string
}

// file_identity identifies the file i, which is in the directory parent
func file_identity(parent string, i os.FileInfo) file_ident {
	path := filepath.Join(parent, i.Name())
	p, err := windows.UTF16PtrFromString(path)
	if err != nil {
		return file_ident{path: path}
	}
	var flags uint32 = windows.FILE_FLAG_BACKUP_SEMANTICS // needed to open directories
	if i.Mode()&os.ModeSymlink != 0 {
		flags |= windows.FILE_FLAG_OPEN_REPARSE_POINT // the link itself, as lstat() would see it
	}
	h, err := windows.CreateFile(p, 0, windows.FILE_SHARE_READ|windows.FILE_SHARE_WRITE|windows.FILE_SHARE_DELETE, nil, windows.OPEN_EXISTING, flags, 0)
	if err != nil {
		return file_ident{path: path}
	}
	defer windows.CloseHandle(h)
	var info windows.ByHandleFileInformation
	if err = windows.GetFileInformationByHandle(h, &info); err != nil {
		return file_ident{path: path}
	}
	return file_ident{volume: info.VolumeSerialNumber, index_high: info.FileIndexHigh, low: info.FileIndexLow}
}

// Windows file systems have no device files
func device_number(i os.FileInfo) uint64 { return 0 }

func join_at(dir *os.File, name string) string {
	return filepath.Join(dir.Name(), name)
}

func path_error(op string, dir *os.File, name string, err error) error {
	var pe *fs.PathError
	if errors.As(err, &pe) {
		err = pe.Err
	}
	return &fs.PathError{Op: op, Path: join_at(dir, name), Err: err}
}

// MkdirAt creates a new subdirectory named 'name' inside the directory
// pointed to by parentDir.
func MkdirAt(parentDir *os.File, name string, perm os.FileMode) error {
	if err := os.Mkdir(join_at(parentDir, name), perm); err != nil {
		return path_error("mkdirat", parentDir, name, err)
	}
	return nil
}

// OpenAt opens a file relative to the directory pointed to by dirFile.
// Matches the behavior of os.Open (read-only).
func OpenAt(dirFile *os.File, name string) (*os.File, error) {
	return os.Open(join_at(dirFile, name))
}

// Opens a directory relative to the directory pointed to by dirFile.
func OpenDirAt(dirFile *os.File, name string) (*os.File, error) {
	f, err := os.Open(join_at(dirFile, name))
	if err != nil {
		return nil, err
	}
	if st, err := f.Stat(); err != nil || !st.IsDir() {
		f.Close()
		if err == nil {
			err = &fs.PathError{Op: "openat", Path: join_at(dirFile, name), Err: windows.ERROR_DIRECTORY}
		}
		return nil, err
	}
	return f, nil
}

// Create a symlink named name in the directory pointed to by dirFile. The
// target of the symlink is set to target
func SymlinkAt(dirFile *os.File, name, target string) error {
	if err := os.Symlink(target, join_at(dirFile, name)); err != nil {
		return path_error("symlinkat", dirFile, name, err)
	}
	return nil
}

// CreateAt creates or truncates a file relative to the directory pointed to by dirFile.
func CreateAt(dirFile *os.File, name string, permissions os.FileMode) (*os.File, error) {
	return os.OpenFile(join_at(dirFile, name), os.O_RDWR|os.O_CREATE|os.O_TRUNC, permissions)
}

// CreateExclusiveAt creates a file relative to the directory pointed to by
// dirFile. Fails if a directory entry with the same name already exists.
func CreateExclusiveAt(dirFile *os.File, name string, permissions os.FileMode) (*os.File, error) {
	return os.OpenFile(join_at(dirFile, name), os.O_RDWR|os.O_CREATE|os.O_EXCL, permissions)
}

// Create the specified directory, open it and return the file object. If the
// directory already exists, it is opened and returned, without changing its
// permissions, matching the behavior of CreateAt().
func CreateDirAt(parent *os.File, name string, permissions os.FileMode) (*os.File, error) {
	if err := MkdirAt(parent, name, permissions); err != nil && !errors.Is(err, fs.ErrExist) {
		return nil, err
	}
	return OpenDirAt(parent, name)
}

// Get file info relative to the parent, follows symlinks
func StatAt(dirFile *os.File, name string) (os.FileInfo, error) {
	return os.Stat(join_at(dirFile, name))
}

// Get file info relative to the parent, does not follow symlinks
func LstatAt(dirFile *os.File, name string) (os.FileInfo, error) {
	return os.Lstat(join_at(dirFile, name))
}

// Remove file relative to parent. Fails for a directory, as unlinkat() does.
func UnlinkAt(parent *os.File, name string) error {
	p, err := windows.UTF16PtrFromString(join_at(parent, name))
	if err == nil {
		err = windows.DeleteFile(p)
	}
	if err != nil {
		return path_error("unlinkat", parent, name, err)
	}
	return nil
}

// Remove empty directory relative to parent
func RemoveDirAt(parent *os.File, name string) error {
	p, err := windows.UTF16PtrFromString(join_at(parent, name))
	if err == nil {
		err = windows.RemoveDirectory(p)
	}
	if err != nil {
		return path_error("unlinkat", parent, name, err)
	}
	return nil
}

// Create a hardlink pointing to oldname called newname relative to the
// specified directories. With follow_symlinks a symlink's target is linked.
func LinkAt(oldparent *os.File, oldname string, newparent *os.File, newname string, follow_symlinks bool) (err error) {
	old := join_at(oldparent, oldname)
	if follow_symlinks {
		if resolved, rerr := filepath.EvalSymlinks(old); rerr == nil {
			old = resolved
		}
	}
	if err = os.Link(old, join_at(newparent, newname)); err != nil {
		var le *os.LinkError
		if errors.As(err, &le) {
			err = le.Err
		}
		err = &os.PathError{Op: "linkat", Path: fmt.Sprintf("%s -> %s", join_at(newparent, newname), old), Err: err}
	}
	return
}

func DupFile(f *os.File) (*os.File, error) {
	var h windows.Handle
	p := windows.CurrentProcess()
	if err := windows.DuplicateHandle(p, windows.Handle(f.Fd()), p, &h, 0, false, windows.DUPLICATE_SAME_ACCESS); err != nil {
		return nil, &os.PathError{Op: "dup", Path: f.Name(), Err: err}
	}
	return os.NewFile(uintptr(h), f.Name()), nil
}

func ReadLinkAt(parent *os.File, name string) (string, error) {
	ans, err := os.Readlink(join_at(parent, name))
	if err != nil {
		return "", path_error("readlinkat", parent, name, err)
	}
	return ans, nil
}

func RenameAt(old_parent *os.File, old_name string, new_parent *os.File, new_name string) error {
	return os.Rename(join_at(old_parent, old_name), join_at(new_parent, new_name))
}

// The POSIX file type and mode bits, which Windows has no definitions of
const (
	s_IFMT   = 0o170000
	s_IFSOCK = 0o140000
	s_IFLNK  = 0o120000
	s_IFREG  = 0o100000
	s_IFBLK  = 0o060000
	s_IFDIR  = 0o040000
	s_IFCHR  = 0o020000
	s_IFIFO  = 0o010000
	s_ISUID  = 0o4000
	s_ISGID  = 0o2000
	s_ISVTX  = 0o1000
)

func ConvertFileModeToUnix(goMode os.FileMode) uint32 {
	unixMode := uint32(goMode.Perm())
	switch {
	case goMode.IsDir():
		unixMode |= s_IFDIR
	case goMode&os.ModeSymlink != 0:
		unixMode |= s_IFLNK
	case goMode&os.ModeNamedPipe != 0:
		unixMode |= s_IFIFO
	case goMode&os.ModeSocket != 0:
		unixMode |= s_IFSOCK
	case goMode&os.ModeDevice != 0:
		if goMode&os.ModeCharDevice != 0 {
			unixMode |= s_IFCHR
		} else {
			unixMode |= s_IFBLK
		}
	default:
		unixMode |= s_IFREG
	}
	if goMode&os.ModeSetuid != 0 {
		unixMode |= s_ISUID
	}
	if goMode&os.ModeSetgid != 0 {
		unixMode |= s_ISGID
	}
	if goMode&os.ModeSticky != 0 {
		unixMode |= s_ISVTX
	}
	return unixMode
}

// Windows has no device files or FIFOs in its file system
func MknodAt(parent *os.File, name string, mode os.FileMode, dev uint64) error {
	return &fs.PathError{Op: "mknodat", Path: join_at(parent, name), Err: errors.ErrUnsupported}
}
