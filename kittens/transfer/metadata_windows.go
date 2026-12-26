// License: GPLv3 Copyright: 2026, Bitaskáld

//go:build windows

package transfer

import (
	"os"
	"time"

	"golang.org/x/sys/windows"
)

// The modification time goes on the file itself, a symlink's on the link.
// Windows files have only a read only attribute for permissions, which
// os.Chmod() sets from the owner's write permission.
func (self *remote_file) apply_metadata() {
	mtime := windows.NsecToFiletime(time.Unix(0, int64(self.mtime)).UnixNano())
	if p, err := windows.UTF16PtrFromString(self.expanded_local_path); err == nil {
		var flags uint32 = windows.FILE_FLAG_BACKUP_SEMANTICS
		if self.ftype == FileType_symlink {
			flags |= windows.FILE_FLAG_OPEN_REPARSE_POINT
		}
		if h, err := windows.CreateFile(p, windows.FILE_WRITE_ATTRIBUTES, windows.FILE_SHARE_READ|windows.FILE_SHARE_WRITE|windows.FILE_SHARE_DELETE, nil, windows.OPEN_EXISTING, flags, 0); err == nil {
			_ = windows.SetFileTime(h, nil, &mtime, &mtime)
			windows.CloseHandle(h)
		}
	}
	if self.ftype != FileType_symlink {
		_ = os.Chmod(self.expanded_local_path, self.permissions)
	}
}
