// License: GPLv3 Copyright: 2026, Bitaskáld

//go:build windows

package dnd

import "os"

// os.SameFile works with what os.Stat() returns, which utils.StatAt() and
// utils.LstatAt() return on Windows
func same_file(a, b os.FileInfo) (bool, error) {
	return os.SameFile(a, b), nil
}
