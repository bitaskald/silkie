// License: GPLv3 Copyright: 2026, Bitaskáld

package utils

import (
	"os"
	"time"
)

// StatResult is what lstat() says of a file, on every platform
type StatResult struct {
	// The type and permission bits
	Mode                os.FileMode
	Dev, Ino, Nlink     uint64
	Mtime, Atime, Ctime time.Time
}

func (s *StatResult) IsRegular() bool { return s.Mode.Type() == 0 }
