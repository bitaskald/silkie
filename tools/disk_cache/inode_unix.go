// License: GPLv3 Copyright: 2026, Bitaskáld

//go:build !windows

package disk_cache

import (
	"io/fs"
	"syscall"
)

func inode_of(fi fs.FileInfo) uint64 {
	if stat, ok := fi.Sys().(*syscall.Stat_t); ok {
		return stat.Ino
	}
	return 0
}
