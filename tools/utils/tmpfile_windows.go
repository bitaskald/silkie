// License: GPLv3 Copyright: 2026, Bitaskáld

//go:build windows

package utils

import (
	"fmt"
	"io/fs"
	"os"
	"path/filepath"

	"golang.org/x/sys/windows"
)

// CreateAnonymousTemp creates a file that is deleted when it is closed: an
// open file cannot be deleted on Windows unless it was opened to allow it.
// Windows files have no POSIX permissions, so perms are ignored.
func CreateAnonymousTemp(dir string, perms ...fs.FileMode) (*os.File, error) {
	if dir == "" {
		dir = os.TempDir()
	}
	for try := 0; ; try++ {
		path := filepath.Join(dir, "tmp-"+RandomFilename())
		p, err := windows.UTF16PtrFromString(path)
		if err != nil {
			return nil, err
		}
		h, err := windows.CreateFile(
			p, windows.GENERIC_READ|windows.GENERIC_WRITE, windows.FILE_SHARE_READ|windows.FILE_SHARE_WRITE|windows.FILE_SHARE_DELETE, nil,
			windows.CREATE_NEW, windows.FILE_ATTRIBUTE_TEMPORARY|windows.FILE_FLAG_DELETE_ON_CLOSE, 0)
		if err == windows.ERROR_FILE_EXISTS && try < 10000 {
			continue
		}
		if err != nil {
			return nil, &fs.PathError{Op: "createtemp", Path: path, Err: err}
		}
		return os.NewFile(uintptr(h), path), nil
	}
}

var _ = fmt.Print
