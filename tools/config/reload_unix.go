// License: GPLv3 Copyright: 2026, Bitaskáld

//go:build !windows

package config

import (
	"github.com/shirou/gopsutil/v4/process"
	"golang.org/x/sys/unix"
)

// send_reload_signal asks kitty to reload its configuration, with SIGUSR1
func send_reload_signal(p *process.Process) error {
	return p.SendSignal(unix.SIGUSR1)
}
