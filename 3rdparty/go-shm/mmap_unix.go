// License: GPLv3 Copyright: 2022, Kovid Goyal, <kovid at kovidgoyal.net>
//go:build !windows

package shm

import (
	"errors"
	"os"

	"golang.org/x/sys/unix"
)

func mmap(sz int, access AccessFlags, fd int, off int64) ([]byte, error) {
	flags := unix.MAP_SHARED
	prot := unix.PROT_READ
	switch access {
	case COPY:
		prot |= unix.PROT_WRITE
		flags = unix.MAP_PRIVATE
	case WRITE:
		prot |= unix.PROT_WRITE
	}

	b, err := unix.Mmap(fd, off, sz, prot, flags)
	if err != nil {
		return nil, err
	}
	return b, nil
}

func munmap(s []byte) error {
	return unix.Munmap(s)
}

func ftruncate(f *os.File, size int64) (err error) {
	for {
		if err = unix.Ftruncate(int(f.Fd()), size); !errors.Is(err, unix.EINTR) {
			return
		}
	}
}

func msync(region []byte) error {
	return unix.Msync(region, unix.MS_SYNC)
}

func open_file(path string, flag int, perm os.FileMode) (*os.File, error) {
	return os.OpenFile(path, flag, perm)
}

func ensure_shm_dir() {}
