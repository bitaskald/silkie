// License: GPLv3 Copyright: 2026, Bitaskáld

//go:build windows

package config

import (
	"errors"

	"github.com/shirou/gopsutil/v4/process"
)

// Windows has no signals to send another process
func send_reload_signal(p *process.Process) error {
	return errors.ErrUnsupported
}
