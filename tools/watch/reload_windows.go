// License: GPLv3 Copyright: 2026, Bitaskáld

//go:build windows

package watch

import "errors"

// Windows has no signals to send another process
func signal_kitty_to_reload_config(kitty_pid int) error {
	return errors.ErrUnsupported
}
