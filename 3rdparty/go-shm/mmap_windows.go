// License: GPLv3 Copyright: 2026, Bitaskáld
//go:build windows

package shm

import (
	"errors"
	"io/fs"
	"os"
	"unsafe"

	"golang.org/x/sys/windows"
)

func mmap(sz int, access AccessFlags, fd int, off int64) ([]byte, error) {
	if sz <= 0 {
		return nil, errors.New("cannot map an empty region")
	}
	protect, view := uint32(windows.PAGE_READONLY), uint32(windows.FILE_MAP_READ)
	switch access {
	case COPY:
		protect, view = windows.PAGE_WRITECOPY, windows.FILE_MAP_COPY
	case WRITE:
		protect, view = windows.PAGE_READWRITE, windows.FILE_MAP_WRITE
	}
	end := uint64(off) + uint64(sz)
	mapping, err := windows.CreateFileMapping(windows.Handle(fd), nil, protect, uint32(end>>32), uint32(end), nil)
	if err != nil {
		return nil, os.NewSyscallError("CreateFileMapping", err)
	}
	// The view keeps the mapping alive, its handle is not needed after this
	defer windows.CloseHandle(mapping)
	addr, err := windows.MapViewOfFile(mapping, view, uint32(uint64(off)>>32), uint32(off), uintptr(sz))
	if err != nil {
		return nil, os.NewSyscallError("MapViewOfFile", err)
	}
	return unsafe.Slice((*byte)(unsafe.Pointer(addr)), sz), nil
}

func munmap(s []byte) error {
	if len(s) == 0 {
		return nil
	}
	return windows.UnmapViewOfFile(uintptr(unsafe.Pointer(&s[0])))
}

func ftruncate(f *os.File, size int64) error {
	return f.Truncate(size)
}

func msync(region []byte) error {
	if len(region) == 0 {
		return nil
	}
	return windows.FlushViewOfFile(uintptr(unsafe.Pointer(&region[0])), uintptr(len(region)))
}

func ensure_shm_dir() {
	_ = os.MkdirAll(SHM_DIR, 0700)
}

// open_file opens a file allowing it to be deleted while open, as the C side
// of Silkie does: os.OpenFile() does not share deletion, so a reader holding
// the file open would make unlinking it fail.
func open_file(path string, flag int, perm os.FileMode) (*os.File, error) {
	p, err := windows.UTF16PtrFromString(path)
	if err != nil {
		return nil, &fs.PathError{Op: "open", Path: path, Err: err}
	}
	var access uint32 = windows.GENERIC_READ
	if flag&(os.O_WRONLY|os.O_RDWR) != 0 {
		access |= windows.GENERIC_WRITE
	}
	var disposition uint32 = windows.OPEN_EXISTING
	switch {
	case flag&os.O_CREATE != 0 && flag&os.O_EXCL != 0:
		disposition = windows.CREATE_NEW
	case flag&os.O_CREATE != 0 && flag&os.O_TRUNC != 0:
		disposition = windows.CREATE_ALWAYS
	case flag&os.O_CREATE != 0:
		disposition = windows.OPEN_ALWAYS
	case flag&os.O_TRUNC != 0:
		disposition = windows.TRUNCATE_EXISTING
	}
	h, err := windows.CreateFile(
		p, access, windows.FILE_SHARE_READ|windows.FILE_SHARE_WRITE|windows.FILE_SHARE_DELETE, nil, disposition,
		windows.FILE_ATTRIBUTE_TEMPORARY|windows.FILE_ATTRIBUTE_NOT_CONTENT_INDEXED, 0)
	if err != nil {
		return nil, &fs.PathError{Op: "open", Path: path, Err: err}
	}
	return os.NewFile(uintptr(h), path), nil
}
