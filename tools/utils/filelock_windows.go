// License: GPLv3 Copyright: 2026, Bitaskáld

//go:build windows

package utils

import (
	"io/fs"
	"math"
	"os"

	"golang.org/x/sys/windows"
)

// Locks on the whole file, as flock() takes. LockFileEx() locks a range of
// bytes, which may lie beyond the end of the file: the largest range is the
// whole file whatever its size.
func lock_file(f *os.File, flags uint32, opname string) error {
	ol := new(windows.Overlapped)
	if err := windows.LockFileEx(windows.Handle(f.Fd()), flags, 0, math.MaxUint32, math.MaxUint32, ol); err != nil {
		return &fs.PathError{Op: opname, Path: f.Name(), Err: err}
	}
	return nil
}

func LockFileShared(f *os.File) error {
	return lock_file(f, 0, "shared flock()")
}

func LockFileExclusive(f *os.File) error {
	return lock_file(f, windows.LOCKFILE_EXCLUSIVE_LOCK, "exclusive flock()")
}

func UnlockFile(f *os.File) error {
	ol := new(windows.Overlapped)
	if err := windows.UnlockFileEx(windows.Handle(f.Fd()), 0, math.MaxUint32, math.MaxUint32, ol); err != nil {
		return &fs.PathError{Op: "unlock flock()", Path: f.Name(), Err: err}
	}
	return nil
}
