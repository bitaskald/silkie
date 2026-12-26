// License: GPLv3 Copyright: 2026, Bitaskáld

//go:build windows

package utils

import (
	"os"
	"time"
	"unsafe"

	"golang.org/x/sys/windows"
)

// FILE_BASIC_INFO, which GetFileInformationByHandleEx() fills
type file_basic_info struct {
	CreationTime, LastAccessTime, LastWriteTime, ChangeTime int64
	FileAttributes                                          uint32
	_                                                       uint32
}

func filetime_to_time(ft int64) time.Time {
	f := windows.Filetime{LowDateTime: uint32(ft), HighDateTime: uint32(uint64(ft) >> 32)}
	return time.Unix(0, f.Nanoseconds())
}

// Lstat is lstat() of path: its type and permissions as os.Lstat() gives
// them, its volume and file index as device and inode, and its times, of
// which the change time is the time its data or metadata last changed, as
// on POSIX
func Lstat(path string) (*StatResult, error) {
	fi, err := os.Lstat(path)
	if err != nil {
		return nil, err
	}
	ans := &StatResult{Mode: fi.Mode(), Mtime: fi.ModTime(), Atime: fi.ModTime(), Ctime: fi.ModTime(), Nlink: 1}
	p, err := windows.UTF16PtrFromString(path)
	if err != nil {
		return nil, &os.PathError{Op: "lstat", Path: path, Err: err}
	}
	h, err := windows.CreateFile(p, windows.FILE_READ_ATTRIBUTES, windows.FILE_SHARE_READ|windows.FILE_SHARE_WRITE|windows.FILE_SHARE_DELETE, nil,
		windows.OPEN_EXISTING, windows.FILE_FLAG_BACKUP_SEMANTICS|windows.FILE_FLAG_OPEN_REPARSE_POINT, 0)
	if err != nil {
		return ans, nil // what os.Lstat() said is all that can be known
	}
	defer windows.CloseHandle(h)
	var info windows.ByHandleFileInformation
	if windows.GetFileInformationByHandle(h, &info) == nil {
		ans.Dev = uint64(info.VolumeSerialNumber)
		ans.Ino = uint64(info.FileIndexHigh)<<32 | uint64(info.FileIndexLow)
		ans.Nlink = uint64(info.NumberOfLinks)
	}
	var basic file_basic_info
	if windows.GetFileInformationByHandleEx(h, windows.FileBasicInfo, (*byte)(unsafe.Pointer(&basic)), uint32(unsafe.Sizeof(basic))) == nil {
		ans.Mtime = filetime_to_time(basic.LastWriteTime)
		ans.Atime = filetime_to_time(basic.LastAccessTime)
		ans.Ctime = filetime_to_time(basic.ChangeTime)
	}
	return ans, nil
}

// FileDevIno is the volume and file index of the file at path, which fi, from
// os.Stat() or os.Lstat() of path, describes: of the link itself if fi is of
// a symlink
func FileDevIno(path string, fi os.FileInfo) (dev, ino uint64, err error) {
	p, err := windows.UTF16PtrFromString(path)
	if err != nil {
		return 0, 0, err
	}
	var flags uint32 = windows.FILE_FLAG_BACKUP_SEMANTICS
	if fi.Mode()&os.ModeSymlink != 0 {
		flags |= windows.FILE_FLAG_OPEN_REPARSE_POINT
	}
	h, err := windows.CreateFile(p, 0, windows.FILE_SHARE_READ|windows.FILE_SHARE_WRITE|windows.FILE_SHARE_DELETE, nil, windows.OPEN_EXISTING, flags, 0)
	if err != nil {
		return 0, 0, &os.PathError{Op: "open", Path: path, Err: err}
	}
	defer windows.CloseHandle(h)
	var info windows.ByHandleFileInformation
	if err = windows.GetFileInformationByHandle(h, &info); err != nil {
		return 0, 0, &os.PathError{Op: "GetFileInformationByHandle", Path: path, Err: err}
	}
	return uint64(info.VolumeSerialNumber), uint64(info.FileIndexHigh)<<32 | uint64(info.FileIndexLow), nil
}

// Windows has no O_NOFOLLOW: callers check that the file is not a link first
const O_NOFOLLOW = 0
