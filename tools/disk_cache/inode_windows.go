// License: GPLv3 Copyright: 2026, Bitaskáld

//go:build windows

package disk_cache

import "io/fs"

// The file information of os.Stat() on Windows has no file index
func inode_of(fi fs.FileInfo) uint64 { return 0 }
