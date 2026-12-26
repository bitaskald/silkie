// License: GPLv3 Copyright: 2026, Bitaskáld
//go:build windows

package shm

import (
	"os"
	"path/filepath"
)

// Windows has no POSIX shared memory. Silkie keeps its shared memory objects
// in files in this folder, see shm_open() in kitty/win32_posix.c, which must
// use the same folder.
var SHM_DIR = filepath.Join(os.TempDir(), "silkie-shm")
