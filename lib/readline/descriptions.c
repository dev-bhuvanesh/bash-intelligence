/* descriptions.c -- Bash IntelliSense: real descriptions for
   commands and their flags. */

/* Copyright (C) 2026 Free Software Foundation, Inc.

   This file is part of the GNU Readline Library (Readline).

   Readline is free software: you can redistribute it and/or modify it
   under the terms of the GNU General Public License as published by
   the Free Software Foundation, either version 3 of the License, or
   (at your option) any later version.

   Readline is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with Readline.  If not, see <http://www.gnu.org/licenses/>.

   See descriptions.h for the design: curated tables first, a cached
   one-time whatis(1) lookup for anything else, and no placeholder
   text ever - an item without a real description is not offered. */

#define READLINE_LIBRARY

#if defined (HAVE_CONFIG_H)
#  include <config.h>
#endif

#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <fcntl.h>
#include <sys/time.h>
#include <sys/wait.h>

#include "rldefs.h"
#include "xmalloc.h"
#include "descriptions.h"

#define SUGG_DESC_FLAGLIST_MAX 32

/* ------------------------------------------------------------------ */
/*			 Curated command table			      */
/* ------------------------------------------------------------------ */

typedef struct cmd_desc_ent
{
  const char *cmd;
  const char *desc;
}
cmd_desc_ent_t;

/* Sorted by command name.  A linear scan over a couple hundred short
   strings costs far less than the readdir/stat calls already on this
   path, and runs at most once per keystroke for the commands actually
   visible in the popup window. */
static const cmd_desc_ent_t cmd_descs[] =
{
  { "apt",	"Manage packages (Debian/Ubuntu)" },
  { "awk",	"Process text fields" },
  { "base64",	"Encode/decode base64" },
  { "basename", "Strip path" },
  { "bash",	"Run shell" },
  { "bc",	"Do math" },
  { "bg",	"Resume in background" },
  { "cal",	"Show calendar" },
  { "cat",	"Show file contents" },
  { "cd", "Change directory" },
  { "chgrp",	"Change group" },
  { "chmod",	"Change file permissions" },
  { "chown",	"Change file owner" },
  { "cksum",	"Show checksum" },
  { "clear",	"Clear screen" },
  { "cmp",	"Compare bytes" },
  { "comm",	"Compare sorted files" },
  { "cp", "Copy files" },
  { "curl",	"Fetch URL" },
  { "cut",	"Extract fields" },
  { "date",	"Show date/time" },
  { "dd",	"Copy raw data" },
  { "df",	"Show disk usage" },
  { "diff",	"Compare files" },
  { "dig",	"Query DNS" },
  { "dirname",	"Strip name" },
  { "docker", "Manage containers" },
  { "du",	"Show file sizes" },
  { "echo",	"Print text" },
  { "egrep",	"Search with regex" },
  { "env",	"Show environment" },
  { "export",	"Set environment var" },
  { "expr",	"Evaluate expression" },
  { "false",	"Return failure" },
  { "fc",	"Edit/rerun history" },
  { "fg",	"Bring to foreground" },
  { "file",	"Show file type" },
  { "find",	"Search files" },
  { "free", "Show memory usage" },
  { "fuser",	"Find process users" },
  { "gcc",	"Compile C code" },
  { "getopts",	"Parse options" },
  { "git",	"Version control" },
  { "gpg",	"Encrypt/decrypt data" },
  { "grep",	"Search text" },
  { "groups",	"Show user groups" },
  { "gunzip",	"Decompress files" },
  { "gzip", "Compress files" },
  { "head",	"Show first lines" },
  { "history", "Show command history" },
  { "hostname", "Show hostname" },
  { "htop",	"Show processes live" },
  { "id",	"Show user IDs" },
  { "ifconfig", "Show network info" },
  { "install",	"Copy with attributes" },
  { "ip",	"Show network info" },
  { "jobs",	"List jobs" },
  { "join",	"Join files" },
  { "journalctl", "View system logs" },
  { "kill",	"Stop process" },
  { "killall",	"Stop processes" },
  { "less",	"View file" },
  { "ln",	"Create link" },
  { "ld",	"Link object files" },
  { "locate",	"Find file fast" },
  { "lp",	"Print a file" },
  { "ls",	"List files" },
  { "lsblk",	"List disks" },
  { "lscpu",	"Show CPU info" },
  { "lsi",	"List with icons" },
  { "lsof", "List open files" },
  { "lsusb", "List USB devices" },
  { "man",	"Show manual" },
  { "md5sum",	"Show MD5 hash" },
  { "mkdir", "Create directories" },
  { "mkfifo",	"Create named pipe" },
  { "mktemp",	"Create temp file" },
  { "more",	"View file" },
  { "mount",	"Mount filesystem" },
  { "mv",	"Move files" },
  { "nano",	"Edit text" },
  { "nc",	"Read/write network data" },
  { "netstat",	"Show connections" },
  { "nice",	"Set priority" },
  { "nl",	"Number file lines" },
  { "nohup",	"Ignore hangup signal" },
  { "nproc",	"Show CPU count" },
  { "nslookup", "Query DNS" },
  { "openssl",	"TLS/crypto toolkit" },
  { "passwd",	"Change password" },
  { "paste",	"Merge lines" },
  { "pgrep",	"Find process" },
  { "ping",	"Test connection" },
  { "pkg",	"Manage software" },
  { "pkill",	"Stop process" },
  { "printenv",	"Show environment" },
  { "printf",	"Format and print" },
  { "ps",	"Show processes" },
  { "pwd",	"Show current directory" },
  { "readlink", "Resolve symlink" },
  { "realpath", "Resolve full path" },
  { "reboot",	"Restart system" },
  { "renice",	"Change priority" },
  { "rev",	"Reverse line characters" },
  { "rm",	"Remove files" },
  { "rmdir",	"Remove empty directory" },
  { "rsync",	"Sync files" },
  { "scp",	"Copy over SSH" },
  { "sed",	"Edit text stream" },
  { "seq",	"Print number sequence" },
  { "shred",	"Securely delete file" },
  { "shuf",	"Shuffle lines" },
  { "shutdown", "Shut down system" },
  { "sleep",	"Pause execution" },
  { "sort",	"Sort lines" },
  { "split",	"Split file" },
  { "ss",	"Show connections" },
  { "ssh",	"Remote login" },
  { "ssh-keygen", "Generate SSH key" },
  { "stat",	"Show file details" },
  { "strings",	"Show text strings" },
  { "su",	"Switch user" },
  { "sudo",	"Run as root" },
  { "systemctl", "Manage services" },
  { "tac",	"Reverse line order" },
  { "tail",	"Show last lines" },
  { "tar", "Archive files" },
  { "tee",	"Split output stream" },
  { "telnet",	"Connect via Telnet" },
  { "time",	"Time a command" },
  { "top",	"Show processes live" },
  { "touch",	"Create/update file" },
  { "tr",	"Translate characters" },
  { "traceroute", "Trace network path" },
  { "true",	"Return success" },
  { "type",	"Show command type" },
  { "ulimit",	"Show/set limits" },
  { "umount",	"Unmount filesystem" },
  { "uname",	"Show system info" },
  { "uniq",	"Remove duplicates" },
  { "unzip",	"Extract archive" },
  { "uptime",	"Show system uptime" },
  { "useradd",	"Add user" },
  { "userdel",	"Delete user" },
  { "usermod",	"Modify user" },
  { "vi",	"Edit text" },
  { "vim",	"Edit text" },
  { "wait",	"Wait for job" },
  { "wc",	"Count lines/words" },
  { "wget",	"Download file" },
  { "which",	"Find command path" },
  { "who",	"Show logged-in users" },
  { "whoami",	"Show current user" },
  { "xargs",	"Build command lines" },
  { "xz",	"Compress files" },
  { "yes",	"Repeat output" },
  { "zip",	"Create archive" },
  { "alias",	"Create command alias" },
  { "apropos",	"Search command descriptions" },
  { "ar",	"Create archive files" },
  { "arch",	"Show system architecture" },
  { "at",	"Schedule a command" },
  { "batch",	"Queue a command" },
  { "blkid",	"Show block device" },
  { "break",	"Exit a loop" },
  { "builtin",	"Run shell builtin" },
  { "cc",	"Compile C code" },
  { "chage",	"Change password aging" },
  { "chattr",	"Change file attributes" },
  { "chcon",	"Change SELinux context" },
  { "chroot",	"Change root directory" },
  { "chsh",	"Change login shell" },
  { "column",	"Format columns" },
  { "command",	"Run a command" },
  { "continue",	"Skip loop iteration" },
  { "crontab",	"Edit scheduled tasks" },
  { "declare",	"Declare a variable" },
  { "depmod",	"Build module dependencies" },
  { "dirs",	"Show directory stack" },
  { "dmesg",	"Show kernel messages" },
  { "dpkg",	"Manage Debian packages" },
  { "dpkg-query",	"Query package database" },
  { "dstat",	"Show system stats" },
  { "dumpe2fs",	"Show filesystem info" },
  { "ed",	"Simple text editor" },
  { "enable",	"Enable/disable a builtin" },
  { "eval",	"Evaluate a string" },
  { "exec",	"Replace shell process" },
  { "exit",	"Exit the shell" },
  { "fallocate",	"Preallocate file space" },
  { "fdisk",	"Partition a disk" },
  { "ffmpeg",	"Convert audio/video" },
  { "finger",	"Show user info" },
  { "flock",	"Lock a file" },
  { "fsck",	"Check filesystem" },
  { "getent",	"Query system databases" },
  { "getfacl",	"Show file ACLs" },
  { "gparted",	"Partition disks (GUI)" },
  { "groupadd",	"Add a group" },
  { "groupdel",	"Delete a group" },
  { "groupmod",	"Modify a group" },
  { "hash",	"Show command locations" },
  { "hexdump",	"Show hex dump" },
  { "hostnamectl",	"Manage hostname" },
  { "hwclock",	"Show/set hardware clock" },
  { "iconv",	"Convert text encoding" },
  { "ifdown",	"Disable network interface" },
  { "ifup",	"Enable network interface" },
  { "info",	"Read documentation" },
  { "init",	"Start system services" },
  { "iostat",	"Show I/O statistics" },
  { "iptables",	"Configure firewall rules" },
  { "java",	"Run Java program" },
  { "javac",	"Compile Java code" },
  { "jq",	"Process JSON data" },
  { "kexec",	"Boot new kernel" },
  { "keyctl",	"Manage kernel keyring" },
  { "last",	"Show login history" },
  { "lastb",	"Show failed logins" },
  { "lastlog",	"Show last logins" },
  { "ldconfig",	"Update library cache" },
  { "ldd",	"Show library deps" },
  { "let",	"Evaluate arithmetic" },
  { "local",	"Declare local variable" },
  { "logger",	"Log a message" },
  { "login",	"Log in" },
  { "logname",	"Show login name" },
  { "logout",	"End login session" },
  { "logrotate",	"Rotate log files" },
  { "lshw",	"List hardware" },
  { "lsmod",	"List kernel modules" },
  { "lsns",	"List namespaces" },
  { "lspci",	"List PCI devices" },
  { "mail",	"Send/read mail" },
  { "mapfile",	"Read into array" },
  { "mdadm",	"Manage RAID arrays" },
  { "modinfo",	"Show module info" },
  { "modprobe",	"Load kernel module" },
  { "mysqldump",	"Backup MySQL database" },
  { "newgrp",	"Change active group" },
  { "nmap",	"Scan network" },
  { "nmcli",	"Manage network connections" },
  { "nsenter",	"Enter a namespace" },
  { "ntpdate",	"Sync system clock" },
  { "od",	"Dump file octal/hex" },
  { "openvpn",	"Connect via VPN" },
  { "parted",	"Partition a disk" },
  { "patch",	"Apply a patch" },
  { "perl",	"Run Perl script" },
  { "php",	"Run PHP script" },
  { "pidof",	"Find process ID" },
  { "pip3",	"Install Python packages" },
  { "pkgconf",	"Query package config" },
  { "popd",	"Pop directory stack" },
  { "pushd",	"Push directory stack" },
  { "pstree",	"Show process tree" },
  { "python",	"Run Python script" },
  { "qemu-img",	"Manage disk images" },
  { "quota",	"Show disk quota" },
  { "quotacheck",	"Check disk quotas" },
  { "raid",	"Manage RAID array" },
  { "read",	"Read input line" },
  { "readelf",	"Show ELF info" },
  { "readonly",	"Mark variable read-only" },
  { "resize2fs",	"Resize ext filesystem" },
  { "return",	"Return from function" },
  { "route",	"Show/edit routing table" },
  { "rpm",	"Manage RPM packages" },
  { "sar",	"Show system activity" },
  { "screen",	"Run detachable session" },
  { "sensors",	"Show hardware temperatures" },
  { "service",	"Control a service" },
  { "setfacl",	"Set file ACLs" },
  { "sftp",	"SSH file transfer" },
  { "shift",	"Shift positional params" },
  { "shopt",	"Set shell options" },
  { "smartctl",	"Check disk health" },
  { "source",	"Run script inline" },
  { "ss64",	"Show socket stats" },
  { "strace",	"Trace system calls" },
  { "swapoff",	"Disable swap space" },
  { "swapon",	"Enable swap space" },
  { "sysctl",	"Configure kernel params" },
  { "syslog",	"System logging" },
  { "tcpdump",	"Capture network packets" },
  { "test",	"Evaluate a condition" },
  { "timedatectl",	"Manage system time" },
  { "timeout",	"Limit run time" },
  { "tload",	"Show system load" },
  { "tmux",	"Run detachable session" },
  { "tput",	"Query terminal capabilities" },
  { "tune2fs",	"Tune filesystem settings" },
  { "udevadm",	"Manage device events" },
  { "ufw",	"Manage firewall (Ubuntu)" },
  { "umask",	"Show/set file mask" },
  { "unalias",	"Remove an alias" },
  { "unset",	"Remove a variable" },
  { "unshare",	"New namespace run" },
  { "unxz",	"Decompress .xz files" },
  { "vgcreate",	"Create LVM group" },
  { "vmstat",	"Show memory/CPU stats" },
  { "vpnc",	"Connect Cisco VPN" },
  { "w",	"Show logged-in users" },
  { "watch",	"Repeat a command" },
  { "whatis",	"Show one-line description" },
  { "whereis",	"Locate a command/manual" },
  { "xdg-open",	"Open with default" },
  { "xrandr",	"Configure display settings" },
  { "yum",	"Manage packages (RHEL)" },
  { "zcat",	"View gzip contents" },
  { "zfs",	"Manage ZFS filesystem" },
  { "zpool",	"Manage ZFS pool" },
  { "tc",	"Show traffic control" },
  { "taskset",	"Set CPU affinity" },
  { "tclsh",	"Run Tcl shell" },
  { "tapestat",	"Show tape statistics" },
  { "acpi",	"Show battery status" },
  { "addgroup",	"Add a group" },
  { "adduser",	"Add a user" },
  { "apt-cache",	"Query package cache" },
  { "apt-get",	"Manage packages" },
  { "aspell",	"Check spelling" },
  { "aa-status",	"Show AppArmor status" },
  { "bind",	"Show key bindings" },
  { "bzip2",	"Compress a file" },
  { "bunzip2",	"Decompress a file" },
  { "clamscan",	"Scan for viruses" },
  { "cpio",	"Copy file archives" },
  { "cpupower",	"Manage CPU power" },
  { "csplit",	"Split by pattern" },
  { "curlftpfs",	"Mount FTP filesystem" },
  { "dash",	"POSIX-compliant shell" },
  { "dc",	"Reverse-polish calculator" },
  { "deluser",	"Remove a user" },
  { "delgroup",	"Remove a group" },
  { "diff3",	"Compare three files" },
  { "dos2unix",	"Convert line endings" },
  { "unix2dos",	"Convert line endings" },
  { "dselect",	"Manage packages (old)" },
  { "efibootmgr",	"Manage EFI boot" },
  { "envsubst",	"Substitute env variables" },
  { "etckeeper",	"Track /etc changes" },
  { "expand",	"Tabs to spaces" },
  { "unexpand",	"Spaces to tabs" },
  { "faillog",	"Show login failures" },
  { "fc-list",	"List installed fonts" },
  { "fold",	"Wrap text lines" },
  { "fmt",	"Reformat text" },
  { "fping",	"Ping multiple hosts" },
  { "fuse",	"Mount user filesystem" },
  { "fwupdmgr",	"Manage firmware updates" },
  { "genisoimage",	"Create ISO image" },
  { "gnome-terminal",	"Open GNOME terminal" },
  { "gsettings",	"Change GNOME settings" },
  { "hd",	"Show hex dump" },
  { "hostid",	"Show host ID" },
  { "hping3",	"Craft network packets" },
  { "htpasswd",	"Manage password files" },
  { "iconvconfig",	"Configure iconv" },
  { "idn",	"Convert internationalized domains" },
  { "ionice",	"Set I/O priority" },
  { "ip6tables",	"Configure IPv6 firewall" },
  { "iptraf",	"Monitor network traffic" },
  { "irqbalance",	"Balance interrupt load" },
  { "kbd_mode",	"Show keyboard mode" },
  { "killall5",	"Kill all processes" },
  { "lsattr",	"List file attributes" },
  { "lslocks",	"List file locks" },
  { "lsipc",	"Show IPC facilities" },
  { "lspcmcia",	"List PCMCIA devices" },
  { "mcookie",	"Generate random cookie" },
  { "mesg",	"Control terminal messages" },
  { "mkswap",	"Set up swap" },
  { "mtr",	"Trace network route" },
  { "ncal",	"Show a calendar" },
  { "neofetch",	"Show system info" },
  { "nload",	"Show network bandwidth" },
  { "numactl",	"Control NUMA policy" },
  { "openssl-vulnkey",	"Check SSL keys" },
  { "pactl",	"Control PulseAudio" },
  { "pango-view",	"View text (Pango)" },
  { "pathchk",	"Check pathname validity" },
  { "pinky",	"Show user info" },
  { "pmap",	"Show memory map" },
  { "printcap",	"Show printer capabilities" },
  { "procinfo",	"Show system info" },
  { "pwgen",	"Generate random passwords" },
  { "pwck",	"Check password file" },
  { "qalc",	"Command-line calculator" },
  { "resolvectl",	"Manage DNS resolution" },
  { "rfkill",	"Manage radio devices" },
  { "rmmod",	"Remove kernel module" },
  { "runlevel",	"Show system runlevel" },
  { "setsid",	"Start new session" },
  { "setterm",	"Set terminal attributes" },
  { "sg",	"Run as group" },
  { "skill",	"Send named signal" },
  { "slabtop",	"Show slab usage" },
  { "snice",	"Renice by name" },
  { "stap",	"Run SystemTap script" },
  { "statx",	"Show file status" },
  { "swaplabel",	"Label swap device" },
  { "sysstat",	"Show system statistics" },
  { "tmpwatch",	"Remove old files" },
  { "truncate",	"Shrink or extend" },
  { "tset",	"Set terminal type" },
  { "tsort",	"Topological sort" },
  { "tty",	"Show terminal name" },
  { "tzselect",	"Select time zone" },
  { "uuidgen",	"Generate a UUID" },
  { "vdir",	"List directory (verbose)" },
  { "vlock",	"Lock virtual console" },
  { "wall",	"Broadcast a message" },
  { "wavemon",	"Monitor wireless signal" },
  { "wipefs",	"Wipe filesystem signatures" },
  { "write",	"Message a user" },
  { "xxd",	"Make hex dump" },
  { "zenity",	"Show GUI dialog" },
  { "zramctl",	"Manage zram devices" },
  { "l2ping",	"Ping Bluetooth device" },
  { "l2test",	"Test Bluetooth L2CAP" },
  { "laptop-detect",	"Detect laptop hardware" },
  { "lavadecode",	"Decode Lava files" },
  { "ld.bfd",	"Link object files" },
  { "ld.gold",	"Link object files" },
  { "libreoffice",	"Open office suite" },
  { "link",	"Create hard link" },
  { "linkicc",	"Link ICC profiles" },
  { "linux-boot-prober",	"Detect other OSes" },
  { "linux-check-removal",	"Check kernel removal" },
  { "linux-run-hooks",	"Run kernel hooks" },
  { "linux-update-symlinks",	"Update kernel symlinks" },
  { "linux-version",	"Show kernel version" },
  { "update-alternatives",	"Manage default commands" },
  { "update-grub",	"Rebuild boot menu" },
  { "update-initramfs",	"Rebuild boot image" },
  { "update-rc.d",	"Manage startup scripts" },
  { "update-ca-certificates",	"Update trusted certificates" },
  { "update-locale",	"Set system locale" },
  { "update-mime",	"Update MIME database" },
  { "update-desktop-database",	"Update app database" },
  { "update-manager",	"Check for updates" },
  { "debconf-show",	"Show package config" },
  { "dpkg-reconfigure",	"Reconfigure a package" },
  { "dpkg-divert",	"Redirect file path" },
  { "dpkg-deb",	"Build/inspect .deb files" },
  { "dpkg-source",	"Extract source packages" },
  { "apt-mark",	"Mark package state" },
  { "apt-key",	"Manage package keys" },
  { "apt-file",	"Search package contents" },
  { "aptitude",	"Manage packages (menu)" },
  { "snap",	"Manage snap packages" },
  { "snapd",	"Snap package daemon" },
  { "flatpak",	"Manage flatpak apps" },
  { "do-release-upgrade",	"Upgrade Ubuntu release" },
  { "unattended-upgrade",	"Auto-install updates" },
  { "needrestart",	"Check services restart" },
  { "ubuntu-drivers",	"Manage device drivers" },
  { "ubuntu-support-status",	"Show support status" },
  { "lsb_release",	"Show distro version" },
  { "os-release",	"Show OS release" },
  { "livecd-rootfs",	"Build live image" },
  { "casper",	"Live CD tool" },
  { "localc",	"LibreOffice spreadsheet" },
  { "locale",	"Show locale settings" },
  { "locale-check",	"Check locale support" },
  { "locale-gen",	"Generate system locales" },
  { "localectl",	"Manage system locale" },
  { "localedef",	"Compile locale definitions" },
  { "localsearch",	"Search local files" },
  { "lodraw",	"LibreOffice drawing app" },
  { "loffice",	"LibreOffice launcher" },
  { "lofromtemplate",	"Create from template" },
  { "loimpress",	"LibreOffice presentations" },
  { "lomath",	"LibreOffice formula editor" },
  { "loweb",	"LibreOffice web editor" },
  { "e4defrag",	"Defragment ext4 files" },
  { "eatmydata",	"Disable disk syncing" },
  { "aa-enforce",	"Enforce AppArmor profile" },
  { "aa-complain",	"AppArmor complain mode" },
  { "abrt-cli",	"Show crash reports" },
  { "accessdb",	"Query man-db cache" },
  { "addpart",	"Add disk partition" },
  { "agetty",	"Manage login terminal" },
  { "air-import",	"Import media files" },
  { "alien",	"Convert package formats" },
  { "alsamixer",	"Adjust audio mixer" },
  { "aplay",	"Play audio file" },
  { "apport-cli",	"Report a crash" },
  { "apturl",	"Install via URL" },
  { "arecord",	"Record audio" },
  { "arping",	"Ping via ARP" },
  { "asciidoc",	"Convert AsciiDoc text" },
  { "atq",	"List scheduled jobs" },
  { "atrm",	"Remove scheduled job" },
  { "attr",	"Show extended attributes" },
  { "autoconf",	"Generate configure script" },
  { "automake",	"Generate Makefile.in" },
  { "avahi-browse",	"Browse network services" },
  { "badblocks",	"Scan bad blocks" },
  { "banner",	"Print large text" },
  { "base32",	"Encode/decode base32" },
  { "baobab",	"Show disk usage" },
  { "beep",	"Play beep sound" },
  { "bg5",	"Run job background" },
  { "blockdev",	"Show block device" },
  { "bluetoothctl",	"Manage Bluetooth devices" },
  { "bmaptool",	"Copy disk image" },
  { "bootctl",	"Manage boot loader" },
  { "brctl",	"Manage network bridges" },
  { "bsdtar",	"Archive files (BSD)" },
  { "btmon",	"Monitor Bluetooth traffic" },
  { "byobu",	"Terminal multiplexer wrapper" },
  { "bzcat",	"View bzip2 file" },
  { "bzgrep",	"Search bzip2 file" },
  { "cairo-clock",	"Analog desktop clock" },
  { "calc",	"Command-line calculator" },
  { "captoinfo",	"Convert termcap format" },
  { "catman",	"Cache man pages" },
  { "cdda2wav",	"Rip audio CD" },
  { "cdparanoia",	"Rip audio CD" },
  { "certtool",	"Manage TLS certificates" },
  { "chcpu",	"Enable/disable CPUs" },
  { "chfn",	"Change user info" },
  { "chvt",	"Switch virtual terminal" },
  { "cifsiostat",	"Show CIFS I/O" },
  { "colcrt",	"Filter nroff output" },
  { "colordiff",	"Colorized diff output" },
  { "colrm",	"Remove text columns" },
  { "consolekit",	"Manage user sessions" },
  { "cpufreq-info",	"Show CPU frequency" },
  { "createrepo",	"Create RPM repository" },
  { "cryptdisks",	"Manage encrypted disks" },
  { "ctrlaltdel",	"Set reboot behavior" },
  { "cupsctl",	"Configure CUPS printing" },
  { "cvs",	"Version control (legacy)" },
  { "dbus-launch",	"Start D-Bus session" },
  { "dbus-monitor",	"Monitor D-Bus messages" },
  { "dbus-send",	"Send D-Bus message" },
  { "dconf",	"Manage GNOME settings" },
  { "debootstrap",	"Bootstrap Debian system" },
  { "debsums",	"Verify package checksums" },
  { "desktop-file-validate",	"Validate .desktop file" },
  { "dhclient",	"Request DHCP address" },
  { "dialog",	"Show text dialog" },
  { "diskscan",	"Scan bad disk" },
  { "dmidecode",	"Show hardware info" },
  { "dmsetup",	"Manage device mapper" },
  { "dnsdomainname",	"Show DNS domain" },
  { "dosfsck",	"Check FAT filesystem" },
  { "dosfslabel",	"Label FAT filesystem" },
  { "dpkg-buildpackage",	"Build a package" },
  { "dpkg-scanpackages",	"Scan package index" },
  { "dumpkeys",	"Show keyboard mapping" },
  { "e2undo",	"Undo filesystem change" },
  { "eject",	"Eject removable media" },
  { "elfedit",	"Edit ELF headers" },
  { "emacsclient",	"Connect to Emacs" },
  { "enscript",	"Text to PostScript" },
  { "entropy",	"Show system entropy" },
  { "evtest",	"Test input devices" },
  { "exiftool",	"Read/edit file metadata" },
  { "exportfs",	"Manage NFS exports" },
  { "eyesight",	"Adjust display gamma" },
  { "namei",	"Show pathname resolution" },
  { "nautilus",	"GNOME file manager" },
  { "nautilus-autorun-software",	"Autorun media software" },
  { "nautilus-sendto",	"Send file via" },
  { "nawk",	"Pattern text processor" },
  { "nc.openbsd",	"Network connections tool" },
  { "neqn",	"Format math text" },
  { "c++filt",	"Demangle C++ symbols" },
  { "c89",	"ANSI C89 compiler" },
  { "c99",	"ANSI C99 compiler" },
  { "c_rehash",	"Rebuild certificate links" },
  { "calibrate_ppa",	"Calibrate PPA device" },
  { "caller",	"Show call stack" },
  { "canberra-gtk-play",	"Play a sound" },
  { "ec2metadata",	"Show EC2 metadata" },
  { "editor",	"Default text editor" },
  { "editres",	"Edit X resources" },
  { "efibootdump",	"Dump EFI boot" },
  { "lessecho",	"Escape shell metacharacters" },
  { "lessfile",	"Preprocess for less" },
  { "lesskey",	"Configure less keys" },
  { "lesspipe",	"Preprocess for less" },
  { "lexgrog",	"Parse man headers" },
  { "libnetcfg",	"Configure Perl networking" },
  { "anacron",	"Run scheduled jobs" },
  { "aplaymidi",	"Play MIDI file" },
  { "aplaymidi2",	"Play MIDI file" },
  { "apparmor_parser",	"Load AppArmor profiles" },
  { "apparmor_status",	"Show AppArmor status" },
  { "applygnupgdefaults",	"Apply GnuPG defaults" },
  { "apport-bug",	"Report a bug" },
  { "apport-collect",	"Collect crash data" },
  { "apport-unpack",	"Unpack crash report" },
  { "airscan-discover",	"Find network scanners" },
  { "alsa",	"ALSA sound system" },
  { "alsa-info",	"Show ALSA info" },
  { "alsabat",	"Test audio hardware" },
  { "alsabat-test",	"Test audio hardware" },
  { "alsactl",	"Save/restore audio state" },
  { "alsaloop",	"Loop audio devices" },
  { "alsatplg",	"Compile audio topology" },
  { "alsaucm",	"Manage audio use-cases" },
  { "amidi",	"Send/receive MIDI data" },
  { "amixer",	"Control audio mixer" },
  { "apt-cdrom",	"Add CD-ROM source" },
  { "apt-config",	"Query APT configuration" },
  { "apt_hook_ubuntu_virt",	"Ubuntu virtualization hook" },
  { "aptd",	"APT daemon service" },
  { "aptdcon",	"Control APT daemon" },
  { "arecordmidi",	"Record MIDI data" },
  { "arecordmidi2",	"Record MIDI data" },
  { "arm2hpdl",	"Convert ARM firmware" },
  { "arpd",	"ARP cache daemon" },
  { "arptables",	"Configure ARP filtering" },
  { "arptables-nft",	"Configure ARP filtering" },
  { "arptables-nft-restore",	"Restore ARP rules" },
  { "arptables-nft-save",	"Save ARP rules" },
  { "arptables-restore",	"Restore ARP rules" },
  { "arptables-save",	"Save ARP rules" },
  { "arptables-translate",	"Translate ARP rules" },
  { "appres",	"List X resources" },
  { "appstreamcli",	"Query AppStream data" },
  { "apt-add-repository",	"Add package repository" },
  { "add-apt-repository",	"Add package repository" },
  { "aa-teardown",	"Disable all AppArmor" },
  { "aa-enabled",	"Check AppArmor enabled" },
  { "aa-exec",	"Run under AppArmor" },
  { "aa-features-abi",	"Show AppArmor features" },
  { "aa-load",	"Load AppArmor profile" },
  { "aa-remove-unknown",	"Remove unknown profiles" },
  { "aconnect",	"Connect MIDI ports" },
  { "acpidbg",	"Debug ACPI events" },
  { "add-shell",	"Add valid shell" },
  { "addgnupghome",	"Create GnuPG home" },
  { "as",	"GNU assembler" },
  { "aseqdump",	"Show MIDI events" },
  { "aseqnet",	"Network MIDI sequencer" },
  { "aseqsend",	"Send MIDI events" },
  { "aspell-autobuildhash",	"Build spelling dictionaries" },
  { "aspell-import",	"Import spelling dictionary" },
  { "axfer",	"Record/play audio (ALSA)" },
  { "addr2line",	"Address to line" },

  /* ---------------------------------------------------------------- */
  /*  Derived offline from the system's man-db index, plus .desktop    */
  /*  Comment= text for GUI apps and hand-written entries for shell    */
  /*  keywords (whatis either has no page for those or returns the     */
  /*  wrong one - `whatis select` gives the section-2 syscall).        */
  /*  The shell still only does a table lookup at redraw time.         */
  /* ---------------------------------------------------------------- */
  { "!",	"Negate exit status" },
  { "3cpio",	"Manage initrd cpio archives" },
  { ":",	"Do nothing, return true" },
  { "[",	"Test a condition" },
  { "[[",	"Test a condition (extended)" },
  { "]]",	"End an extended test" },
  { "argdist-bpfcc",	"Trace a function and display a histogram or frequency count" },
  { "avahi-daemon",	"Avahi mDNS/DNS-SD daemon" },
  { "b2sum",	"Print or check the BLAKE2b checksums" },
  { "basenc",	"Encode/decode data and print to standard output" },
  { "bashbug",	"Report a bug in bash" },
  { "bashreadline-bpfcc",	"Print entered bash commands system wide" },
  { "bashreadline.bt",	"Print bash commands system wide" },
  { "bdftopcf",	"Convert X font from BDF to Portable Compiled Format" },
  { "bdftruncate",	"Generate truncated BDF font from ISO 10646-1-encoded BDF font" },
  { "bindsnoop-bpfcc",	"Trace bind() system calls" },
  { "biolatency-bpfcc",	"Summarize block device I/O latency as a histogram" },
  { "biolatency.bt",	"Block I/O latency as a histogram" },
  { "biolatpcts-bpfcc",	"Monitor IO latency distribution of a block device" },
  { "biopattern-bpfcc",	"Identify random/sequential disk access patterns" },
  { "biosdecode",	"BIOS information decoder" },
  { "biosnoop-bpfcc",	"Trace block device I/O and print details incl" },
  { "biosnoop.bt",	"Block I/O tracing tool, showing per I/O latency" },
  { "biostacks.bt",	"Show disk I/O latency with initialization stacks" },
  { "biotop-bpfcc",	"Block device (disk) I/O by process top" },
  { "bison",	"Project parser generator" },
  { "bison.yacc",	"Project parser generator" },
  { "bitesize-bpfcc",	"Summarize block device I/O size as a histogram" },
  { "bitesize.bt",	"Show disk I/O size as a histogram" },
  { "blkdeactivate",	"Utility to deactivate block devices" },
  { "blkdiscard",	"Discard sectors on a device" },
  { "bluemoon",	"Bluemoon configuration utility" },
  { "bluetooth-sendto",	"GTK application for transferring files over Bluetooth" },
  { "bluetoothd",	"Bluetooth daemon" },
  { "boltctl",	"Control the thunderbolt device manager" },
  { "bpflist-bpfcc",	"Display processes currently using BPF programs and maps" },
  { "bpftool",	"Tool for inspection and simple manipulation of eBPF programs and maps" },
  { "bpftrace",	"High-level tracing language" },
  { "brave",	"Access the Internet" },
  { "bridge",	"Show / manipulate bridge addresses and devices" },
  { "brltty",	"Refreshable braille display driver for Linux/Unix" },
  { "broadwayd",	"Broadway display server" },
  { "btattach",	"Attach serial devices to BlueZ stack" },
  { "btmgmt",	"Interactive bluetooth management tool" },
  { "btrfsdist-bpfcc",	"Summarize btrfs operation latency" },
  { "btrfsslower-bpfcc",	"Trace slow btrfs file operations, with per-event details" },
  { "busctl",	"Introspect the bus" },
  { "busybox",	"Tiny UNIX utilities in one binary" },
  { "bwrap",	"Container setup utility" },
  { "bzcmp",	"Compare bzip2 compressed files" },
  { "bzdiff",	"Compare bzip2 compressed files" },
  { "bzegrep",	"Search possibly bzip2 compressed files for a regular expression" },
  { "bzexe",	"Compress executable files in place" },
  { "bzfgrep",	"Search possibly bzip2 compressed files for a regular expression" },
  { "bzip2recover",	"Recovers data from damaged bzip2 files" },
  { "bzless",	"File perusal filter for crt viewing of bzip2 compressed text" },
  { "bzmore",	"File perusal filter for crt viewing of bzip2 compressed text" },
  { "c++",	"C and C++ compiler" },
  { "c89-gcc",	"ANSI (1989) C compiler" },
  { "c99-gcc",	"ANSI (1999) C compiler" },
  { "cachestat-bpfcc",	"Statistics for linux page cache hit/miss ratios" },
  { "cachetop-bpfcc",	"Statistics for linux page cache hit/miss ratios per processes" },
  { "cancel",	"Cancel jobs" },
  { "capable-bpfcc",	"Trace security capability checks (cap_capable())" },
  { "capable.bt",	"Trace security capability checks (cap_capable())" },
  { "capsh",	"Capability shell wrapper" },
  { "case",	"Match a value against patterns" },
  { "cd-create-profile",	"Color Manager Profile Creation Tool" },
  { "cd-fix-profile",	"Color Manager Testing Tool" },
  { "cd-it8",	"Color Manager Testing Tool" },
  { "cfdisk",	"Display or manipulate a disk partition table" },
  { "cgdisk",	"Curses-based GUID partition table (GPT) manipulator" },
  { "chacl",	"Change the access control list of a file or directory" },
  { "chardet",	"Universal character encoding detector" },
  { "chardetect",	"Universal character encoding detector" },
  { "chat",	"Automated conversational script with a modem" },
  { "check-bios-nx",	"Determine if BIOS has blocked CPU's NX capabilities" },
  { "check-language-support",	"Returns the list of missing packages in order to provide" },
  { "chgpasswd",	"Update group passwords in batch mode" },
  { "choom",	"Display and adjust OOM-killer score" },
  { "chpasswd",	"Update passwords in batch mode" },
  { "chronyc",	"Command-line interface for chrony daemon" },
  { "chronyd",	"Chrony daemon" },
  { "chrt",	"Manipulate the real-time attributes of a process" },
  { "ciptool",	"Bluetooth Common ISDN Access Profile" },
  { "ckbcomp",	"Compile a XKB keyboard description to a keymap suitable for loadkeys" },
  { "claude-desktop",	"Desktop application for Claude.ai" },
  { "clear_console",	"Clear the console" },
  { "cloud-id",	"Report the canonical cloud-id for this instance" },
  { "cloud-init",	"Cloud instance initialization" },
  { "cloud-init-per",	"Run a command with arguments at a specific frequency" },
  { "cobjnew-bpfcc",	"Summarize object allocations in high-level languages" },
  { "code",	"Code Editing" },
  { "codepage",	"Extract a codepage from an MSDOS codepage file" },
  { "col",	"Filter reverse line feeds from input" },
  { "coldreboot",	"Force a cold reboot bypassing kexec-tools default" },
  { "colormgr",	"Color Manager Testing Tool" },
  { "compactsnoop-bpfcc",	"Trace compact zone events" },
  { "compgen",	"Generate completion matches" },
  { "complete",	"Define completion rules" },
  { "compopt",	"Modify completion options" },
  { "coproc",	"Run a command as a coprocess" },
  { "corelist",	"Commandline frontend to Module::CoreList" },
  { "coreutils",	"GNU core utilities multi-call binary" },
  { "cpan",	"Easily interact with CPAN from the command line" },
  { "cpan5.40-x86_64-linux-gnu",	"Easily interact with CPAN from the command line" },
  { "cpp",	"C Preprocessor" },
  { "cpp-15",	"C preprocessor" },
  { "cpudist-bpfcc",	"On- and off-CPU task time as a histogram" },
  { "cpuunclaimed-bpfcc",	"Sample CPU run queues and calculate unclaimed idle CPU" },
  { "cpuwalk.bt",	"Sample which CPUs are executing processes" },
  { "cracklib-check",	"Check passwords using libcrack2" },
  { "cracklib-format",	"Cracklib dictionary utilities" },
  { "cracklib-packer",	"Cracklib dictionary utilities" },
  { "cracklib-unpacker",	"Cracklib dictionary utilities" },
  { "crash",	"Analyze Linux crash dump data or a live system" },
  { "create-cracklib-dict",	"Check passwords using libcrack2" },
  { "criticalstat-bpfcc",	"Tracer to find and report long atomic critical sections in kernel" },
  { "cron",	"Daemon to execute scheduled commands" },
  { "ctstat",	"Unified linux network statistics" },
  { "cups-browsed",	"Daemon for browsing the Bonjour broadcasts of shared" },
  { "cupsaccept",	"Accept/reject jobs sent to a destination" },
  { "cupsd",	"Cups scheduler" },
  { "cupsdisable",	"Stop/start printers and classes" },
  { "cupsenable",	"Stop/start printers and classes" },
  { "cupsfilter",	"Convert a file to another format using cups filters" },
  { "cupsreject",	"Accept/reject jobs sent to a destination" },
  { "cupstestppd",	"Test conformance of ppd files" },
  { "cvlc",	"VLC media player" },
  { "cvtsudoers.ws",	"Convert between sudoers file formats" },
  { "dbslower-bpfcc",	"Trace MySQL/PostgreSQL server queries slower than a threshold" },
  { "dbstat-bpfcc",	"Collect histograms of MySQL/PostgreSQL query latencies" },
  { "dbus-cleanup-sockets",	"Clean up leftover sockets in a directory" },
  { "dbus-daemon",	"Message bus daemon" },
  { "dbus-run-session",	"Start a process as a new D-Bus session" },
  { "dbus-update-activation-environment",	"Update environment used for D-Bus session services" },
  { "dbus-uuidgen",	"Utility to generate UUIDs" },
  { "dbxtool",	"Modify the dbx revocation list" },
  { "dcb",	"Show / manipulate DCB (Data Center Bridging) settings" },
  { "dcsnoop-bpfcc",	"Trace directory entry cache (dcache) lookups" },
  { "dcsnoop.bt",	"Trace directory entry cache (dcache) lookups" },
  { "dcstat-bpfcc",	"Directory entry cache (dcache) stats" },
  { "ddrescue",	"Data recovery tool" },
  { "ddrescuelog",	"Tool for ddrescue mapfiles" },
  { "ddstdecode",	"Decode a Ricoh DDST stream into human readable form" },
  { "deadlock-bpfcc",	"Find potential deadlocks (lock order inversions) in a running program" },
  { "deallocvt",	"Deallocate unused virtual consoles" },
  { "deb-systemd-helper",	"Subset of systemctl for machines not running systemd" },
  { "deb-systemd-invoke",	"Wrapper around systemctl, respecting policy-rc.d" },
  { "debconf",	"Run a debconf-using program" },
  { "debconf-apt-progress",	"Install packages using debconf to display a progress bar" },
  { "debconf-communicate",	"Communicate with debconf" },
  { "debconf-copydb",	"Copy a debconf database" },
  { "debconf-escape",	"Helper when working with debconf's escape capability" },
  { "debconf-set-selections",	"Insert new values into the debconf database" },
  { "debian-distro-info",	"Provides information about Debian's distributions" },
  { "debugfs",	"Ext2/ext3/ext4 file system debugger" },
  { "deja-dup",	"Desktop backup tool" },
  { "delv",	"DNS lookup and validation utility" },
  { "desktop-file-edit",	"Installation and edition of desktop files" },
  { "desktop-file-install",	"Installation and edition of desktop files" },
  { "devlink",	"Devlink tool" },
  { "dh_bash-completion",	"Install bash completions for package" },
  { "dh_installxmlcatalogs",	"Install and register XML catalog files" },
  { "dh_perl_openssl",	"Add dependencies required for OpenSSL modules" },
  { "dhcpcd",	"DHCP client" },
  { "dir",	"List directory contents" },
  { "dircolors",	"Output commands to set the LS_COLORS environment variable" },
  { "dirmngr",	"GnuPG's network access daemon" },
  { "dirmngr-client",	"Tool to access the Dirmngr services" },
  { "dirtop-bpfcc",	"File reads and writes by directory" },
  { "discord",	"All-in-one voice and text chat" },
  { "disown",	"Remove job from shell" },
  { "distro-info",	"Provides information about the distributions' releases" },
  { "dmstats",	"Device-mapper statistics management" },
  { "dnsmasq",	"Lightweight DHCP and caching DNS server" },
  { "do",	"Begin a loop body" },
  { "domainname",	"Show or set the system's NIS/YP domain name" },
  { "done",	"End a loop body" },
  { "dpkg-architecture",	"Set and determine the architecture for package building" },
  { "dpkg-buildapi",	"Returns the build API level to use during package build" },
  { "dpkg-buildflags",	"Returns build flags to use during package build" },
  { "dpkg-buildtree",	"Helper for build tree operations during package builds" },
  { "dpkg-checkbuilddeps",	"Check build dependencies and conflicts" },
  { "dpkg-distaddfile",	"Add entries to debian/files" },
  { "dpkg-genbuildinfo",	"Generate Debian .buildinfo files" },
  { "dpkg-genchanges",	"Generate Debian .changes files" },
  { "dpkg-gencontrol",	"Generate Debian control files" },
  { "dpkg-gensymbols",	"Generate symbols files" },
  { "dpkg-maintscript-helper",	"Works around known dpkg limitations in maintainer scripts" },
  { "dpkg-mergechangelogs",	"3-way merge of debian/changelog files" },
  { "dpkg-name",	"Rename Debian packages to full package names" },
  { "dpkg-parsechangelog",	"Parse Debian changelog files" },
  { "dpkg-preconfigure",	"Let packages ask questions prior to their installation" },
  { "dpkg-realpath",	"Print the resolved pathname with DPKG_ROOT support" },
  { "dpkg-scansources",	"Create Sources index files" },
  { "dpkg-shlibdeps",	"Generate shared library substvar dependencies" },
  { "dpkg-split",	"Debian package archive split/join tool" },
  { "dpkg-statoverride",	"Override ownership and mode of files" },
  { "dpkg-trigger",	"Package trigger utility" },
  { "dpkg-vendor",	"Queries information about distribution vendors" },
  { "dpll",	"Digital Phase Locked Loop (DPLL) subsystem management" },
  { "dracut",	"Low-level tool for generating an initramfs/initrd image" },
  { "dracut-catimages",	"Creates initial ramdisk image by concatenating images" },
  { "driverless",	"PPD generator utility for driverless printing" },
  { "drsnoop-bpfcc",	"Trace direct reclaim events" },
  { "dump.exfat",	"Show on-disk information of exfat filesystem" },
  { "dvipdf",	"Convert TeX DVI file to PDF using ghostscript and dvips" },
  { "e2freefrag",	"Report free space fragmentation information" },
  { "e2fsck",	"Check a Linux ext2/ext3/ext4 file system" },
  { "e2image",	"Save critical ext2/ext3/ext4 file system metadata to a file" },
  { "e2label",	"Change the label on an ext2/ext3/ext4 file system" },
  { "e2mmpstatus",	"Check MMP status of an ext4 file system" },
  { "e2scrub",	"Check the contents of a mounted ext[234] file system" },
  { "e2scrub_all",	"Check all mounted ext[234] file systems for errors" },
  { "e4crypt",	"Ext4 file system encryption utility" },
  { "ebtables-nft",	"Ethernet bridge frame table administration" },
  { "ebtables-nft-restore",	"Iptables using nftables kernel api" },
  { "ebtables-nft-save",	"Iptables using nftables kernel api" },
  { "ebtables-translate",	"Translation tool to migrate from ebtables to nftables" },
  { "elif",	"Else-if branch" },
  { "else",	"Alternative branch" },
  { "enc2xs",	"- Perl Encode Module Generator" },
  { "encguess",	"Guess character encodings of files" },
  { "enchant-2",	"Spellchecker" },
  { "enchant-lsmod-2",	"List provider and dictionary information" },
  { "eps2eps",	"Ghostscript PostScript 'distiller'" },
  { "eqn",	"Format mathematics (equations) for groff or MathML" },
  { "esac",	"End a case statement" },
  { "esc-m",	"Ease viewing output of driver data" },
  { "ethtool",	"Query or control network driver and hardware settings" },
  { "eutp",	"EuroBraille file transferring" },
  { "ex",	"Vi IMproved, a programmer's text editor" },
  { "execsnoop-bpfcc",	"Trace new processes via exec() syscalls" },
  { "execsnoop.bt",	"Trace new processes via exec() syscalls" },
  { "exfat2img",	"Dump metadata of an exFAT filesystem" },
  { "exfatlabel",	"Get or Set volume label or volume serial of an exFAT filesystem" },
  { "exitsnoop-bpfcc",	"Trace all process termination (exit, fatal signal)" },
  { "expiry",	"Check and enforce password expiration policy" },
  { "ext4dist-bpfcc",	"Summarize ext4 operation latency" },
  { "ext4slower-bpfcc",	"Trace slow ext4 file operations, with per-event details" },
  { "f2fsslower-bpfcc",	"Trace slow f2fs file operations, with per-event details" },
  { "factor",	"Print the prime factors of the given NUMBER(s)" },
  { "faillock",	"Tool for displaying and modifying the authentication failure record files" },
  { "faked-sysv",	"Daemon that remembers fake ownership/permissions of files manipulated by fakeroot processes" },
  { "faked-tcp",	"Daemon that remembers fake ownership/permissions of files manipulated by fakeroot processes" },
  { "fakeroot",	"Run a command in an environment faking root privileges for file manipulation" },
  { "fakeroot-sysv",	"Run a command in an environment faking root privileges for file manipulation" },
  { "fakeroot-tcp",	"Run a command in an environment faking root privileges for file manipulation" },
  { "fatlabel",	"Set or get MS-DOS filesystem label or volume ID" },
  { "fc-cache",	"Build font information cache files" },
  { "fc-cat",	"Read font information cache files" },
  { "fc-conflist",	"List the configuration files processed by Fontconfig" },
  { "fc-match",	"Match available fonts" },
  { "fc-pattern",	"Parse and show pattern" },
  { "fc-query",	"Query font files" },
  { "fc-scan",	"Scan font files or directories" },
  { "fc-validate",	"Validate font files" },
  { "fgconsole",	"Print the number of the active VT" },
  { "fgrep",	"Print lines that match patterns" },
  { "fi",	"End an if statement" },
  { "fidentify",	"Determine file type using PhotoRec database" },
  { "file-roller",	"Archive manager for GNOME" },
  { "file2brl",	"Translate an xml or a text file into an embosser-ready braille file" },
  { "filefrag",	"Report on file fragmentation" },
  { "filegone-bpfcc",	"Trace why file gone (deleted or renamed)" },
  { "filelife-bpfcc",	"Trace the lifespan of short-lived files" },
  { "fileslower-bpfcc",	"Trace slow synchronous file reads and writes" },
  { "filetop-bpfcc",	"File reads and writes by filename and process" },
  { "findfs",	"Find a filesystem by label or UUID" },
  { "findmnt",	"Find a filesystem" },
  { "firefox",	"Fast and private browser" },
  { "firmware-updater",	"Manage firmware on your device" },
  { "fixparts",	"MBR partition table repair utility" },
  { "fonttosfnt",	"Wrap a bitmap font in a sfnt (OpenType) wrapper" },
  { "foo2ddst",	"Convert Ghostscript pbmraw into a DDST printer stream" },
  { "foo2ddst-wrapper",	"Convert Postscript into a DDST printer stream" },
  { "foo2hbpl2",	"Convert Ghostscript pbmraw or bitcmyk format into a ZJS printer stream" },
  { "foo2hbpl2-wrapper",	"Convert Postscript into a ZJS printer stream" },
  { "foo2hiperc",	"Convert Ghostscript pbmraw or bitcmyk format into a HIPERC printer stream" },
  { "foo2hiperc-wrapper",	"Convert Postscript into a HIPERC printer stream" },
  { "foo2hp",	"Convert Ghostscript pbmraw or bitcmyk format into a ZJS printer stream" },
  { "foo2hp2600-wrapper",	"Convert Postscript into a ZJS printer stream" },
  { "foo2lava",	"Convert Ghostscript pbmraw or bitcmyk format into a LAVAFLOW" },
  { "foo2lava-wrapper",	"Convert Postscript into a LAVAFLOW or OPL printer stream" },
  { "foo2oak",	"Convert Ghostscript pbmraw" },
  { "foo2oak-wrapper",	"Convert Postscript into an OAKT printer stream" },
  { "foo2qpdl",	"Convert Ghostscript pbmraw or bitcmyk format into a QPDL printer stream" },
  { "foo2qpdl-wrapper",	"Convert Postscript into a QPDL printer stream" },
  { "foo2slx",	"Convert Ghostscript pbmraw or bitcmyk format into a SLX printer stream" },
  { "foo2slx-wrapper",	"Convert Postscript into a SLX printer stream" },
  { "foo2xqx",	"Convert Ghostscript pbmraw into a XQX printer stream" },
  { "foo2xqx-wrapper",	"Convert Postscript into a XQX printer stream" },
  { "foo2zjs",	"Convert Ghostscript pbmraw or bitcmyk format into a ZJS printer stream" },
  { "foo2zjs-pstops",	"Add PS code for foo2*-wrapper" },
  { "foo2zjs-wrapper",	"Convert Postscript into a ZJS printer stream" },
  { "foomatic-rip",	"Universal print filter/RIP wrapper" },
  { "for",	"Loop over a list of words" },
  { "fprintd-delete",	"Fingerprint management daemon" },
  { "fprintd-enroll",	"Fingerprint management daemon" },
  { "fprintd-list",	"Fingerprint management daemon" },
  { "fprintd-verify",	"Fingerprint management daemon" },
  { "fsck.exfat",	"Check an exFAT filesystem" },
  { "fsck.ext2",	"Check a Linux ext2/ext3/ext4 file system" },
  { "fsck.ext3",	"Check a Linux ext2/ext3/ext4 file system" },
  { "fsck.ext4",	"Check a Linux ext2/ext3/ext4 file system" },
  { "fsck.fat",	"Check and repair MS-DOS FAT filesystems" },
  { "fsck.msdos",	"Check and repair MS-DOS FAT filesystems" },
  { "fsck.vfat",	"Check and repair MS-DOS FAT filesystems" },
  { "fsfreeze",	"Suspend access to a filesystem" },
  { "fstab-decode",	"Run a command with fstab-encoded arguments" },
  { "fstrim",	"Discard unused blocks on a mounted filesystem" },
  { "ftp",	"Internet file transfer program" },
  { "funccount-bpfcc",	"Count function, tracepoint" },
  { "funcinterval-bpfcc",	"Time interval between the same function, tracepoint as a histogram" },
  { "funclatency-bpfcc",	"Time functions and print latency as a histogram" },
  { "funcslower-bpfcc",	"Trace slow kernel or user function calls" },
  { "function",	"Define a shell function" },
  { "funzip",	"Filter for extracting from a ZIP archive in a pipe" },
  { "fusermount",	"Mount and unmount FUSE filesystems" },
  { "fusermount3",	"Mount and unmount FUSE filesystems" },
  { "fwupdtool",	"Standalone firmware update utility" },
  { "g++",	"C and C++ compiler" },
  { "g++-15",	"Project C and C++ compiler" },
  { "gamemode-simulate-game",	"Simulate a game using gamemode" },
  { "gamemoded",	"Daemon that optimises system performance on demand" },
  { "gamemodelist",	"Search for processes running with gamemode" },
  { "gamemoderun",	"Invoke gamemode into any program" },
  { "gamma4scanimage",	"Create a gamma table for scanimage" },
  { "gapplication",	"D-Bus application launcher" },
  { "gatttool",	"Tool for Bluetooth Low Energy device" },
  { "gcalccmd",	"Console calculator" },
  { "gcc-15",	"Project C and C++ compiler" },
  { "gcc-ar",	"Wrapper around ar adding the --plugin option" },
  { "gcc-ar-15",	"Wrapper around ar adding the --plugin option" },
  { "gcc-nm",	"Wrapper around nm adding the --plugin option" },
  { "gcc-nm-15",	"Wrapper around nm adding the --plugin option" },
  { "gcc-ranlib",	"Wrapper around ranlib adding the --plugin option" },
  { "gcc-ranlib-15",	"Wrapper around ranlib adding the --plugin option" },
  { "gcore",	"Generate core files for running processes" },
  { "gcov",	"Coverage testing tool" },
  { "gcov-15",	"Coverage testing tool" },
  { "gcov-dump",	"Offline gcda and gcno profile dump tool" },
  { "gcov-dump-15",	"Offline gcda and gcno profile dump tool" },
  { "gcov-tool",	"Offline gcda profile processing tool" },
  { "gcov-tool-15",	"Offline gcda profile processing tool" },
  { "gdb",	"GNU Debugger" },
  { "gdb-add-index",	"Add index files to speed up GDB" },
  { "gdbus",	"Tool for working with D-Bus objects" },
  { "gdctl",	"GNOME Display Controller" },
  { "gdisk",	"Interactive GUID partition table (GPT) manipulator" },
  { "gdk-pixbuf-csource",	"C code generation utility for GdkPixbuf images" },
  { "gdk-pixbuf-pixdata",	"GDK Pixbuf library" },
  { "gdm3",	"GNOME Display Manager" },
  { "gencat",	"Generate message catalog" },
  { "genl",	"Generic netlink utility frontend" },
  { "geqn",	"Format mathematics (equations) for groff or MathML" },
  { "GET",	"Simple command line user agent" },
  { "getcap",	"Examine file capabilities" },
  { "getconf",	"Query system configuration variables" },
  { "gethostlatency-bpfcc",	"Show latency for getaddrinfo/gethostbyname[2] calls" },
  { "gethostlatency.bt",	"Show latency for getaddrinfo/gethostbyname[2] calls" },
  { "getkeycodes",	"Print kernel scancode-to-keycode mapping table" },
  { "getopt",	"Parse command options" },
  { "getpcaps",	"Display process capabilities" },
  { "getsubids",	"Get the subordinate id ranges for a user" },
  { "gettext",	"Translate message" },
  { "getty",	"Alternative Linux getty" },
  { "ghostscript",	"Ghostscript" },
  { "ginstall-info",	"Update info/dir entries" },
  { "gio",	"GIO commandline tool" },
  { "gio-querymodules",	"GIO module cache creation" },
  { "gipddecode",	"Decode a GIPD stream into human readable form" },
  { "git-receive-pack",	"Receive what is pushed into the repository" },
  { "git-shell",	"Restricted login shell for Git-only SSH access" },
  { "git-upload-archive",	"Send archive back to git-archive" },
  { "git-upload-pack",	"Send objects packed back to git-fetch-pack" },
  { "gjs",	"GNOME JavaScript interpreter" },
  { "gjs-console",	"GNOME JavaScript interpreter" },
  { "glib-compile-schemas",	"GSettings schema compiler" },
  { "gmake",	"Make utility to maintain groups of programs" },
  { "gnome-calculator",	"Desktop calculator" },
  { "gnome-calendar",	"Access and manage your calendars" },
  { "gnome-characters",	"Utility application to find and insert unusual characters" },
  { "gnome-clocks",	"Clocks for world times, plus alarms, stopwatch and a timer" },
  { "gnome-control-center",	"Configure GNOME settings" },
  { "gnome-disk-image-mounter",	"Attach and mount disk images" },
  { "gnome-disks",	"GNOME Disks application" },
  { "gnome-extensions",	"Command line tool for managing GNOME extensions" },
  { "gnome-font-viewer",	"View fonts on your system" },
  { "gnome-help",	"Browse system documentation" },
  { "gnome-keyring",	"Gnome-keyring commandline tool" },
  { "gnome-keyring-3",	"Gnome-keyring commandline tool" },
  { "gnome-keyring-daemon",	"Gnome-keyring daemon" },
  { "gnome-language-selector",	"Graphical language selection utility" },
  { "gnome-logs",	"Log viewer for the systemd journal" },
  { "gnome-service-client",	"GNOME Service Client" },
  { "gnome-session",	"Start the GNOME desktop environment" },
  { "gnome-session-inhibit",	"Inhibit gnome-session functionality" },
  { "gnome-session-quit",	"End the current GNOME session" },
  { "gnome-shell",	"Graphical shell for the GNOME desktop" },
  { "gnome-text-editor",	"View and edit text files" },
  { "gnuarch",	"Print machine hardware name" },
  { "gnub2sum",	"Compute and check BLAKE2 message digest" },
  { "gnubase32",	"Base32 encode/decode data and print to standard output" },
  { "gnubase64",	"Base64 encode/decode data and print to standard output" },
  { "gnubasename",	"Strip directory and suffix from filenames" },
  { "gnubasenc",	"Encode/decode data and print to standard output" },
  { "gnucat",	"Concatenate files and print on the standard output" },
  { "gnuchcon",	"Change file security context" },
  { "gnuchgrp",	"Change group ownership" },
  { "gnuchmod",	"Change file mode bits" },
  { "gnuchown",	"Change file owner and group" },
  { "gnuchroot",	"Run command or interactive shell with special root directory" },
  { "gnucksum",	"Compute and verify file checksums" },
  { "gnucomm",	"Compare two sorted files line by line" },
  { "gnucp",	"Copy files and directories" },
  { "gnucsplit",	"Split a file into sections determined by context lines" },
  { "gnucut",	"Remove sections from each line of files" },
  { "gnudate",	"Print or set the system date and time" },
  { "gnudd",	"Convert and copy a file" },
  { "gnudf",	"Report file system space usage" },
  { "gnudir",	"List directory contents" },
  { "gnudircolors",	"Color setup for ls" },
  { "gnudirname",	"Strip last component from file name" },
  { "gnudu",	"Estimate file space usage" },
  { "gnuecho",	"Display a line of text" },
  { "gnuenv",	"Run a program in a modified environment" },
  { "gnuexpand",	"Convert tabs to spaces" },
  { "gnuexpr",	"Evaluate expressions" },
  { "gnufactor",	"Factor numbers" },
  { "gnufalse",	"Do nothing, unsuccessfully" },
  { "gnufmt",	"Simple optimal text formatter" },
  { "gnufold",	"Wrap each input line to fit in specified width" },
  { "gnugroups",	"Print the groups a user" },
  { "gnuhead",	"Output the first part of files" },
  { "gnuhostid",	"Print the numeric identifier for the current host" },
  { "gnuid",	"Print real and effective user and group IDs" },
  { "gnuinstall",	"Copy files and set attributes" },
  { "gnujoin",	"Join lines of two files on a common field" },
  { "gnulink",	"Call the link function to create a link to a file" },
  { "gnuln",	"Make links between files" },
  { "gnulogname",	"Print user's login name" },
  { "gnuls",	"List directory contents" },
  { "gnumd5sum",	"Compute and check MD5 message digest" },
  { "gnumkdir",	"Make directories" },
  { "gnumkfifo",	"Make FIFOs" },
  { "gnumknod",	"Make block or character special files" },
  { "gnumktemp",	"Create a temporary file or directory" },
  { "gnumv",	"Move (rename) files" },
  { "gnunice",	"Run a program with modified scheduling priority" },
  { "gnunl",	"Number lines of files" },
  { "gnunohup",	"Run a command immune to hangups" },
  { "gnunproc",	"Print the number of processing units available" },
  { "gnunumfmt",	"Convert numbers from/to human-readable strings" },
  { "gnuod",	"Dump files in octal and other formats" },
  { "gnupaste",	"Merge lines of files" },
  { "gnupathchk",	"Check whether file names are valid or portable" },
  { "gnupinky",	"Lightweight finger" },
  { "gnupr",	"Convert text files for printing" },
  { "gnuprintenv",	"Print all or part of environment" },
  { "gnuprintf",	"Format and print data" },
  { "gnuptx",	"Produce a permuted index of file contents" },
  { "gnupwd",	"Print name of current/working directory" },
  { "gnureadlink",	"Print resolved symbolic links or canonical file names" },
  { "gnurealpath",	"Print the resolved path" },
  { "gnurm",	"Remove files or directories" },
  { "gnurmdir",	"Remove empty directories" },
  { "gnuruncon",	"Run command with specified security context" },
  { "gnuseq",	"Print a sequence of numbers" },
  { "gnusha1sum",	"Compute and check SHA1 message digest" },
  { "gnusha224sum",	"Compute and check SHA224 message digest" },
  { "gnusha256sum",	"Compute and check SHA256 message digest" },
  { "gnusha384sum",	"Compute and check SHA384 message digest" },
  { "gnusha512sum",	"Compute and check SHA512 message digest" },
  { "gnushred",	"Overwrite a file to hide its contents" },
  { "gnushuf",	"Generate random permutations" },
  { "gnusleep",	"Delay for a specified amount of time" },
  { "gnusort",	"Sort lines of text files" },
  { "gnusplit",	"Split a file into pieces" },
  { "gnustat",	"Display file or file system status" },
  { "gnustdbuf",	"Run COMMAND, with modified buffering operations for its standard streams" },
  { "gnustty",	"Change and print terminal line settings" },
  { "gnusum",	"Checksum and count the blocks in a file" },
  { "gnusync",	"Synchronize cached writes to persistent storage" },
  { "gnutac",	"Concatenate and print files in reverse" },
  { "gnutail",	"Output the last part of files" },
  { "gnutee",	"Read from standard input and write to standard output and files" },
  { "gnutest",	"Check file types and compare values" },
  { "gnutimeout",	"Run a command with a time limit" },
  { "gnutouch",	"Change file timestamps" },
  { "gnutr",	"Translate or delete characters" },
  { "gnutrue",	"Do nothing, successfully" },
  { "gnutruncate",	"Shrink or extend the size of a file to the specified size" },
  { "gnutsort",	"Perform topological sort" },
  { "gnutty",	"Print the file name of the terminal connected to standard input" },
  { "gnuuname",	"Print system information" },
  { "gnuunexpand",	"Convert spaces to tabs" },
  { "gnuuniq",	"Report or omit repeated lines" },
  { "gnuunlink",	"Call the unlink function to remove the specified file" },
  { "gnuusers",	"Print the user names of users currently logged" },
  { "gnuvdir",	"List directory contents" },
  { "gnuwc",	"Print newline, word" },
  { "gnuwho",	"Show who is logged" },
  { "gnuwhoami",	"Print effective user name" },
  { "gnuyes",	"Output a string repeatedly until killed" },
  { "go",	"Tool for managing Go source code" },
  { "gofmt",	"Format Go programs" },
  { "gpasswd",	"Administer /etc/group and /etc/gshadow" },
  { "gpg-agent",	"Secret key management for GnuPG" },
  { "gpg-connect-agent",	"Communicate with a running agent" },
  { "gpg-mail-tube",	"Encrypt rfc822 formatted mail in a pipeline" },
  { "gpg-wks-client",	"Client for the Web Key Service" },
  { "gpgconf",	"Modify .gnupg home directories" },
  { "gpgparsemail",	"Parse a mail message into an annotated format" },
  { "gpgsm",	"CMS encryption and signing tool" },
  { "gpgsplit",	"Split an OpenPGP message into packets" },
  { "gpgtar",	"Encrypt or sign files into an archive" },
  { "gpgv",	"Verify OpenPGP signatures" },
  { "gpic",	"Compile pictures for troff or TeX" },
  { "gprof",	"Display call graph profile data" },
  { "gprofng",	"Next generation GNU application profiling tool" },
  { "gprofng-archive",	"Archive gprofng experiment data" },
  { "gprofng-collect-app",	"Collect performance data for the target application" },
  { "gprofng-display-html",	"Generate an HTML based directory structure to browse the profiles" },
  { "gprofng-display-src",	"Display source code and optionally disassembly of the target object" },
  { "gprofng-display-text",	"Display the performance data in plain text format" },
  { "grdctl",	"Command line tool for configuring GNOME Remote Desktop" },
  { "gresource",	"GResource tool" },
  { "groff",	"Front end to the GNU roff document formatting system" },
  { "grog",	"Guess the groff formatting command" },
  { "grops",	"Groff output driver for PostScript" },
  { "grotty",	"Groff output driver for typewriter-like (terminal) devices" },
  { "growpart",	"Extend a partition in a partition table to fill available space" },
  { "grpck",	"Verify integrity of group files" },
  { "grpconv",	"Convert to and from shadow passwords and groups" },
  { "grpunconv",	"Convert to and from shadow passwords and groups" },
  { "grub-editenv",	"Edit GRUB environment block" },
  { "grub-file",	"Check file type" },
  { "grub-fstest",	"Debug tool for GRUB filesystem drivers" },
  { "grub-glue-efi",	"Generate a fat binary for EFI" },
  { "grub-install",	"Install GRUB to a device" },
  { "grub-kbdcomp",	"Generate a GRUB keyboard layout file" },
  { "grub-macbless",	"Bless a mac file/directory" },
  { "grub-menulst2cfg",	"Transform legacy menu.lst into grub.cfg" },
  { "grub-mkconfig",	"Generate a GRUB configuration file" },
  { "grub-mkdevicemap",	"Make a device map file automatically" },
  { "grub-mkfont",	"Make GRUB font files" },
  { "grub-mkimage",	"Make a bootable image of GRUB" },
  { "grub-mklayout",	"Generate a GRUB keyboard layout file" },
  { "grub-mknetdir",	"Prepare a GRUB netboot directory" },
  { "grub-mkpasswd-pbkdf2",	"Generate hashed password for GRUB" },
  { "grub-mkrelpath",	"Make a system path relative to its root" },
  { "grub-mkrescue",	"Make a GRUB rescue image" },
  { "grub-mkstandalone",	"Make a memdisk-based GRUB image" },
  { "grub-mount",	"Export GRUB filesystem with FUSE" },
  { "grub-probe",	"Probe device information for GRUB" },
  { "grub-reboot",	"Set the default boot entry for GRUB" },
  { "grub-render-label",	"Generate a .disk_label for Apple Macs" },
  { "grub-script-check",	"Check grub.cfg for syntax errors" },
  { "grub-set-default",	"Set the saved default boot entry for GRUB" },
  { "grub-syslinux2cfg",	"Transform syslinux config into grub.cfg" },
  { "gs",	"Ghostscript" },
  { "gsbj",	"Format and print text for BubbleJet printer using ghostscript" },
  { "gsdj",	"Format and print text for DeskJet printer using ghostscript" },
  { "gsdj500",	"Format and print text for DeskJet 500 BubbleJet using ghostscript" },
  { "gslj",	"Format and print text for LaserJet printer using ghostscript" },
  { "gslp",	"Format and print text using ghostscript" },
  { "gsnd",	"Run ghostscript (PostScript and PDF engine) without display" },
  { "gst-device-monitor-1.0",	"Simple command line testing tool for GStreamer device monitors" },
  { "gst-discoverer-1.0",	"Display file metadata and stream information" },
  { "gst-inspect-1.0",	"Print info about a GStreamer plugin or element" },
  { "gst-launch-1.0",	"Build and run a GStreamer pipeline" },
  { "gst-play-1.0",	"Simple command line playback testing tool" },
  { "gst-stats-1.0",	"Print info gathered from a GStreamer log file" },
  { "gst-typefind-1.0",	"Print Media type of file" },
  { "gstack",	"Print a stack trace of a running program" },
  { "gtbl",	"Prepare tables for groff documents" },
  { "gtk-builder-tool",	"GtkBuilder file utility" },
  { "gtk-encode-symbolic-svg",	"Symbolic icon conversion utility" },
  { "gtk-launch",	"Launch an application" },
  { "gtk-query-settings",	"Utility to print name and value of all GtkSettings properties" },
  { "gtk-update-icon-cache",	"Icon theme caching utility" },
  { "gtk4-broadwayd",	"Broadway display server" },
  { "gtk4-builder-tool",	"GtkBuilder File Utility" },
  { "gtk4-encode-symbolic-svg",	"Symbolic icon conversion utility" },
  { "gtk4-image-tool",	"Image Utility" },
  { "gtk4-launch",	"Launch an application" },
  { "gtk4-path-tool",	"GskPath Utility" },
  { "gtk4-query-settings",	"Print name and value of GTK settings" },
  { "gtk4-rendernode-tool",	"GskRenderNode Utility" },
  { "gtk4-update-icon-cache",	"Icon theme caching utility" },
  { "gzexe",	"Compress executable files in place" },
  { "h2ph",	"Convert .h C header files to .ph Perl header files" },
  { "h2xs",	"Convert .h C header files to Perl extensions" },
  { "halt",	"Power off, reboot, or halt the machine" },
  { "hardirqs-bpfcc",	"Measure hard IRQ (hard interrupt) event time" },
  { "hardlink",	"Link multiple copies of a file" },
  { "hbpldecode",	"Decode a HBPL stream into human readable form" },
  { "hciattach",	"Attach serial devices via UART HCI to BlueZ stack" },
  { "hciconfig",	"Configure Bluetooth devices" },
  { "hcitool",	"Configure Bluetooth connections" },
  { "hdparm",	"Get/set SATA/IDE device parameters" },
  { "HEAD",	"Simple command line user agent" },
  { "heif-thumbnailer",	"Create thumbnails from HEIC/HEIF files" },
  { "help",	"Show builtin help" },
  { "helpztags",	"Generate the help tags file for directory" },
  { "hex2hcd",	"Broadcom Bluetooth firmware converter" },
  { "hipercdecode",	"Decode a HIPERC stream into human readable form" },
  { "host",	"DNS lookup utility" },
  { "hp-align",	"Printer Cartridge Alignment Utility" },
  { "hp-check",	"Dependency/Version Check Utility" },
  { "hp-clean",	"Printer Printhead Cleaning Utility" },
  { "hp-colorcal",	"Printer Cartridge Color Calibration Utility" },
  { "hp-config_usb_printer",	"HP device config using USB" },
  { "hp-doctor",	"Self Diagnse Utility and Healing Utility" },
  { "hp-firmware",	"Firmware Download Utility" },
  { "hp-info",	"Device Information Utility" },
  { "hp-levels",	"Supply Levels Utility" },
  { "hp-logcapture",	"HPLIP logs capture Utility" },
  { "hp-makeuri",	"Device URI Creation Utility" },
  { "hp-pkservice",	"Policy Kit Service" },
  { "hp-plugin",	"Plugin Download and Install Utility" },
  { "hp-probe",	"Printer Discovery Utility" },
  { "hp-query",	"Model Query Utility" },
  { "hp-scan",	"Scan Utility" },
  { "hp-setup",	"Printer/Fax Setup Utility" },
  { "hp-testpage",	"Testpage Print Utility" },
  { "hp-timedate",	"Time/Date Utility" },
  { "hwctl",	"CLI tool to check hardware certification status" },
  { "i386",	"Change reported architecture in new program environment and/or set personality flags" },
  { "ibus",	"Command line utility for ibus" },
  { "ibus-daemon",	"Daemon program for ibus" },
  { "ibus-setup",	"Configuration program for ibus" },
  { "ibus-table-createdb",	"Create ibus-table database from table source" },
  { "iceauth",	"ICE authority file utility" },
  { "iecset",	"Set or dump IEC958 status bits" },
  { "if",	"Run commands conditionally" },
  { "im-config",	"Set up input method framework configuration" },
  { "im-launch",	"Launch input method and execute session program" },
  { "in",	"Introduce a word list" },
  { "inetutils-telnet",	"User interface to the TELNET protocol" },
  { "infobrowser",	"Read Info documents" },
  { "infocmp",	"Compare or print out terminfo descriptions" },
  { "infotocap",	"Convert a terminfo description into a termcap description" },
  { "inject-bpfcc",	"Injects appropriate error into function if input call chain and predicates" },
  { "inputattach",	"Attach a serial line to an input-layer device" },
  { "insmod",	"Simple program to insert a module into the Linux Kernel" },
  { "install-info",	"Update info/dir entries" },
  { "install-sgmlcatalog",	"Maintain transitional SGML catalog" },
  { "installkernel",	"Install a new kernel image" },
  { "instmodsh",	"Shell to examine installed modules" },
  { "invoke-rc.d",	"Executes System-V style init script actions" },
  { "ip6tables-apply",	"Safer way to update iptables remotely" },
  { "ip6tables-legacy",	"Iptables using old getsockopt/setsockopt-based kernel api" },
  { "ip6tables-legacy-restore",	"Iptables using old getsockopt/setsockopt-based kernel api" },
  { "ip6tables-legacy-save",	"Iptables using old getsockopt/setsockopt-based kernel api" },
  { "ip6tables-nft",	"Iptables using nftables kernel api" },
  { "ip6tables-nft-restore",	"Iptables using nftables kernel api" },
  { "ip6tables-nft-save",	"Iptables using nftables kernel api" },
  { "ip6tables-restore",	"Restore IPv6 Tables" },
  { "ip6tables-restore-translate",	"Translation tool to migrate from iptables to nftables" },
  { "ip6tables-save",	"Dump iptables rules" },
  { "ip6tables-translate",	"Translation tool to migrate from ip6tables to nftables" },
  { "ipcmk",	"Make various IPC resources" },
  { "ipcrm",	"Remove certain IPC resources" },
  { "ipcs",	"Show information on IPC facilities" },
  { "ipp-usb",	"Daemon for IPP over USB printer support" },
  { "ippevepcl",	"Pcl and postscript print commands for ippeveprinter" },
  { "ippeveprinter",	"Ipp everywhere printer application for cups" },
  { "ippeveps",	"Pcl and postscript print commands for ippeveprinter" },
  { "ippfind",	"Find internet printing protocol printers" },
  { "ipptool",	"Perform internet printing protocol requests" },
  { "iptables-apply",	"Safer way to update iptables remotely" },
  { "iptables-legacy",	"Iptables using old getsockopt/setsockopt-based kernel api" },
  { "iptables-legacy-restore",	"Iptables using old getsockopt/setsockopt-based kernel api" },
  { "iptables-legacy-save",	"Iptables using old getsockopt/setsockopt-based kernel api" },
  { "iptables-nft",	"Iptables using nftables kernel api" },
  { "iptables-nft-restore",	"Iptables using nftables kernel api" },
  { "iptables-nft-save",	"Iptables using nftables kernel api" },
  { "iptables-restore",	"Restore IP Tables" },
  { "iptables-restore-translate",	"Translation tool to migrate from iptables to nftables" },
  { "iptables-save",	"Dump iptables rules" },
  { "iptables-translate",	"Translation tool to migrate from iptables to nftables" },
  { "iptables-xml",	"Convert iptables-save format to XML" },
  { "ischroot",	"Detect if running in a chroot" },
  { "ispell-autobuildhash",	"Autobuilding the ispell hash file for some dicts" },
  { "ispell-wrapper",	"Smart wrapper for ispell" },
  { "iucode-tool",	"Tool to manipulate Intel IA-32/X86-64 microcode bundles" },
  { "iucode_tool",	"Tool to manipulate Intel IA-32/X86-64 microcode bundles" },
  { "javacalls-bpfcc",	"Summarize method calls from high-level languages and Linux syscalls" },
  { "javaflow-bpfcc",	"Print a flow graph of method calls in high-level languages" },
  { "javagc-bpfcc",	"Trace garbage collection events in high-level languages" },
  { "javaobjnew-bpfcc",	"Summarize object allocations in high-level languages" },
  { "javastat-bpfcc",	"Activity stats from high-level languages" },
  { "javathreads-bpfcc",	"Trace thread creation events in Java or pthreads" },
  { "jpgicc",	"Little cms ICC profile applier for JPEG" },
  { "json_pp",	"JSON::PP command utility" },
  { "kbdinfo",	"Obtain information about the status of a console" },
  { "kbdrate",	"Reset the keyboard repeat rate and delay time" },
  { "kbxutil",	"List, export, import Keybox data" },
  { "kdump-config",	"Configure kdump, check status, or save a vmcore file" },
  { "kernel-install",	"Add and remove kernel and initrd images" },
  { "kexec-load-kernel",	"Load the default grub kernel into kexec buffer" },
  { "killsnoop-bpfcc",	"Trace signals issued by the kill() syscall" },
  { "killsnoop.bt",	"Trace signals issued by the kill(), tkill(), tgkill() syscall" },
  { "klockstat-bpfcc",	"Traces kernel mutex lock events and display locks statistics" },
  { "kmod",	"Program to manage Linux Kernel modules" },
  { "kmodsign",	"Kernel module signing tool" },
  { "kvm",	"QEMU User Documentation" },
  { "kvm-ok",	"Check if hardware KVM acceleration is available" },
  { "kvm-spice",	"Compatibility names for qemu-system-x86_64" },
  { "kvmexit-bpfcc",	"Display the exit_reason and its statistics of each vm exit" },
  { "ld.so",	"Dynamic linker/loader" },
  { "ldapadd",	"LDAP modify entry and LDAP add entry tools" },
  { "ldapcompare",	"LDAP compare tool" },
  { "ldapdelete",	"LDAP delete entry tool" },
  { "ldapexop",	"Issue LDAP extended operations" },
  { "ldapmodify",	"LDAP modify entry and LDAP add entry tools" },
  { "ldapmodrdn",	"LDAP rename entry tool" },
  { "ldappasswd",	"Change the password of an LDAP entry" },
  { "ldapsearch",	"LDAP search tool" },
  { "ldapurl",	"LDAP URL formatting tool" },
  { "ldapwhoami",	"LDAP who am i? tool" },
  { "linux32",	"Change reported architecture in new program environment and/or set personality flags" },
  { "linux64",	"Change reported architecture in new program environment and/or set personality flags" },
  { "listres",	"List resources in widgets" },
  { "llcstat-bpfcc",	"Summarize CPU cache references and misses by process" },
  { "lnstat",	"Unified linux network statistics" },
  { "loadkeys",	"Load keyboard translation tables" },
  { "loads.bt",	"Prints load averages" },
  { "loadunimap",	"Load the kernel unicode-to-font mapping table" },
  { "loginctl",	"Control the systemd login manager" },
  { "logsave",	"Save the output of a command in a logfile" },
  { "look",	"Display lines beginning with a given string" },
  { "losetup",	"Set up and control loop devices" },
  { "loupe",	"View and edit images" },
  { "lowntfs-3g",	"Third Generation Read/Write NTFS Driver" },
  { "lowriter",	"LibreOffice office suite" },
  { "lpadmin",	"Configure cups printers and classes" },
  { "lpc",	"Line printer control program" },
  { "lpinfo",	"Show available devices or drivers" },
  { "lpmove",	"Move a job or all jobs to a new destination" },
  { "lpoptions",	"Display or set printer options and defaults" },
  { "lpq",	"Show printer queue status" },
  { "lpr",	"Print files" },
  { "lprm",	"Cancel print jobs" },
  { "lpstat",	"Print cups status information" },
  { "lsinitramfs",	"List content of an initramfs image" },
  { "lsinitrd",	"Tool to show the contents of an initramfs image" },
  { "lspgpot",	"Extracts the ownertrust values from PGP keyrings and list them" },
  { "lspower",	"Enumerate power sources" },
  { "lto-dump",	"Tool for dumping LTO object files" },
  { "lto-dump-15",	"Tool for dumping LTO object files" },
  { "luit",	"Locale and ISO 2022 support for Unicode terminals" },
  { "lwp-download",	"Fetch large files from the web" },
  { "lwp-dump",	"See what headers and content is returned for a URL" },
  { "lwp-mirror",	"Simple mirror utility" },
  { "lwp-request",	"Simple command line user agent" },
  { "lzcat",	"Compress or decompress .xz and .lzma files" },
  { "lzcmp",	"Compare compressed files" },
  { "lzdiff",	"Compare compressed files" },
  { "lzegrep",	"Search possibly-compressed files for patterns" },
  { "lzfgrep",	"Search possibly-compressed files for patterns" },
  { "lzgrep",	"Search possibly-compressed files for patterns" },
  { "lzless",	"View xz or lzma compressed (text) files" },
  { "lzma",	"Compress or decompress .xz and .lzma files" },
  { "lzmainfo",	"Show information stored in the .lzma file header" },
  { "lzmore",	"View xz or lzma compressed (text) files" },
  { "m4",	"Macro processor" },
  { "make-first-existing-target",	"Runs make on one of several targets" },
  { "make-ssl-cert",	"Debconf wrapper for openssl" },
  { "makedumpfile",	"Make a small dumpfile of kdump" },
  { "mako-render",	"Renders Mako templates" },
  { "man-recode",	"Convert manual pages to another encoding" },
  { "mandb",	"Create or update the manual page index caches" },
  { "manpath",	"Determine search path for manual pages" },
  { "mapscrn",	"Load screen output mapping table" },
  { "mawk",	"Pattern scanning and text processing language" },
  { "mbim-network",	"Simple network management of MBIM devices" },
  { "mbimcli",	"Control MBIM devices" },
  { "mdflush-bpfcc",	"Trace md flush events" },
  { "mdflush.bt",	"Trace md flush events" },
  { "mdig",	"DNS pipelined lookup utility" },
  { "memhog",	"Allocates memory with policy for testing" },
  { "memleak-bpfcc",	"Print a summary of outstanding allocations and their call stacks" },
  { "migrate-pubring-from-classic-gpg",	"Migrate a public keyring from 'classic' to 'modern' GnuPG" },
  { "migratepages",	"Migrate the physical location a processes pages" },
  { "migspeed",	"Test the speed of page migration" },
  { "mimeopen",	"Open files by mimetype" },
  { "mimetype",	"Determine file type" },
  { "min12xxw",	"Convert pbmraw streams to Minolta PagePro 12xxW languages" },
  { "mk_modmap",	"Translate a Linux keytable file into an xmodmap file" },
  { "mkdosfs",	"Create an MS-DOS FAT filesystem" },
  { "mke2fs",	"Create an ext2/ext3/ext4 file system" },
  { "mkfontdir",	"Create an index of X font files in a directory" },
  { "mkfontscale",	"Create an index of scalable font files for X" },
  { "mkfs",	"Build a Linux filesystem" },
  { "mkfs.exfat",	"Create an exFAT filesystem" },
  { "mkfs.ext2",	"Create an ext2/ext3/ext4 file system" },
  { "mkfs.ext3",	"Create an ext2/ext3/ext4 file system" },
  { "mkfs.ext4",	"Create an ext2/ext3/ext4 file system" },
  { "mkfs.fat",	"Create an MS-DOS FAT filesystem" },
  { "mkfs.msdos",	"Create an MS-DOS FAT filesystem" },
  { "mkfs.ntfs",	"Create an NTFS file system" },
  { "mkfs.vfat",	"Create an MS-DOS FAT filesystem" },
  { "mkhomedir_helper",	"Helper binary that creates home directories" },
  { "mkinitramfs",	"Low-level tool for generating an initramfs image" },
  { "mklost+found",	"Create a lost+found directory on a mounted ext2/ext3/ext4 file system" },
  { "mknod",	"Create the special file NAME of the given TYPE" },
  { "mkntfs",	"Create an NTFS file system" },
  { "mksquashfs",	"Tool to create and append to squashfs filesystems" },
  { "mmcli",	"Control and monitor the ModemManager" },
  { "ModemManager",	"Mobile broadband modem management daemon" },
  { "mokutil",	"Utility to manipulate machine owner keys" },
  { "mount.fuse",	"Configuration and mount options for FUSE file systems" },
  { "mount.fuse3",	"Configuration and mount options for FUSE file systems" },
  { "mount.lowntfs-3g",	"Third Generation Read/Write NTFS Driver" },
  { "mount.ntfs",	"Third Generation Read/Write NTFS Driver" },
  { "mount.ntfs-3g",	"Third Generation Read/Write NTFS Driver" },
  { "mountpoint",	"See if a directory or file is a mountpoint" },
  { "mountsnoop-bpfcc",	"Trace mount() and umount() syscalls" },
  { "mpris-proxy",	"Bluetooth mpris-proxy" },
  { "mpstat",	"Report processors related statistics" },
  { "mscompress",	"Compress data using LZ77 algorithm" },
  { "msexpand",	"Decompress data compressed using mscompress(1) or COMPRESS.EXE" },
  { "mt",	"Control magnetic tape drive operation" },
  { "mt-gnu",	"Control magnetic tape drive operation" },
  { "mtr-packet",	"Send and receive network probes" },
  { "mysqld_qslower-bpfcc",	"Trace MySQL server queries slower than a threshold" },
  { "naptime.bt",	"Trace voluntary sleep calls" },
  { "netaddr",	"Interactive shell for netaddr Python library" },
  { "netcat",	"Arbitrary TCP and UDP connections and listens" },
  { "netplan",	"Netplan runtime CLI" },
  { "netqtop-bpfcc",	"Summarize PPS, BPS, average size of packets and packet counts ordered" },
  { "netshaper",	"Show / manipulate network device hardware shaping configuration" },
  { "networkctl",	"Query or modify the status of network links" },
  { "networkd-dispatcher",	"Dispatcher service for systemd-networkd connection status changes" },
  { "NetworkManager",	"Network management daemon" },
  { "newgidmap",	"Set the gid mapping of a user namespace" },
  { "newuidmap",	"Set the uid mapping of a user namespace" },
  { "newusers",	"Update and create new users in batch" },
  { "nfnl_osf",	"OS fingerprint loader utility" },
  { "nfsdist-bpfcc",	"Summarize NFS operation latency" },
  { "nfsslower-bpfcc",	"Trace slow NFS file operations, with per-event details" },
  { "ngettext",	"Translate message and choose plural form" },
  { "nhlt-dmic-info",	"Dump microphone array information from ACPI NHLT table" },
  { "nisdomainname",	"Show or set the system's NIS/YP domain name" },
  { "nm",	"List symbols from object files" },
  { "nm-connection-editor",	"Network connection editor for NetworkManager" },
  { "nm-online",	"Ask NetworkManager whether the network is connected" },
  { "nmtui",	"Text User Interface for controlling NetworkManager" },
  { "nmtui-connect",	"Text User Interface for controlling NetworkManager" },
  { "nmtui-edit",	"Text User Interface for controlling NetworkManager" },
  { "nmtui-hostname",	"Text User Interface for controlling NetworkManager" },
  { "nodegc-bpfcc",	"Trace garbage collection events in high-level languages" },
  { "nodestat-bpfcc",	"Activity stats from high-level languages" },
  { "nologin",	"Politely refuse a login" },
  { "notify-send",	"Program to send desktop notifications" },
  { "npx",	"Run a Node package binary" },
  { "nroff",	"Format documents with groff for TTY (terminal) devices" },
  { "nstat",	"Network statistics tools" },
  { "nsupdate",	"Dynamic DNS update utility" },
  { "ntfs-3g",	"Third Generation Read/Write NTFS Driver" },
  { "ntfs-3g.probe",	"Probe an NTFS volume mountability" },
  { "ntfscat",	"Print NTFS files and streams on the standard output" },
  { "ntfsclone",	"Efficiently clone, image, restore or rescue an NTFS" },
  { "ntfscluster",	"Identify files in a specified region of an NTFS volume" },
  { "ntfscmp",	"Compare two NTFS filesystems and tell the differences" },
  { "ntfscp",	"Copy file to an NTFS volume" },
  { "ntfsdecrypt",	"Decrypt or update NTFS files encrypted according to EFS" },
  { "ntfsfallocate",	"Preallocate space to a file on an NTFS volume" },
  { "ntfsfix",	"Fix common errors and force Windows to check NTFS" },
  { "ntfsinfo",	"Dump a file's attributes" },
  { "ntfslabel",	"Display/change the label on an ntfs file system" },
  { "ntfsls",	"List directory contents on an NTFS filesystem" },
  { "ntfsrecover",	"Recover updates committed by Windows on an NTFS volume" },
  { "ntfsresize",	"Resize an NTFS filesystem without data loss" },
  { "ntfssecaudit",	"NTFS Security Data Auditing" },
  { "ntfstruncate",	"Truncate a file on an NTFS volume" },
  { "ntfsundelete",	"Recover a deleted file from an NTFS volume" },
  { "ntfsusermap",	"NTFS Building a User Mapping File" },
  { "ntfswipe",	"Overwrite unused space on an NTFS volume" },
  { "numasched-bpfcc",	"Tracing task switch NUMA" },
  { "numastat",	"Show per-NUMA-node memory statistics for processes and the operating system" },
  { "numfmt",	"Convert numbers from/to human-readable strings" },
  { "nvlc",	"VLC media player" },
  { "oakdecode",	"Decode an OAKT printer stream into human readable form" },
  { "obexctl",	"Command-line interface of BlueZ for OBEX" },
  { "objcopy",	"Copy and translate object files" },
  { "objdump",	"Display information from object files" },
  { "obs-studio",	"Free and Open Source Streaming/Recording Software" },
  { "offcputime-bpfcc",	"Summarize off-CPU time by kernel stack trace" },
  { "offwaketime-bpfcc",	"Summarize blocked time by off-CPU stack + waker stack" },
  { "on_ac_power",	"Test whether computer is running on AC power" },
  { "oomctl",	"Analyze the state stored in systemd-oomd" },
  { "oomkill-bpfcc",	"Trace oom_kill_process()" },
  { "oomkill.bt",	"Trace OOM killer" },
  { "open",	"Opens a file or URL in the user's preferred application" },
  { "opensnoop-bpfcc",	"Trace open() syscalls" },
  { "opensnoop.bt",	"Trace open(), openat(), openat2() syscalls" },
  { "openvt",	"Start a program on a new virtual terminal (VT)" },
  { "opldecode",	"Decode a Raster Object (opl) stream into human readable form" },
  { "orca",	"Scriptable screen reader" },
  { "os-prober",	"Detect other installed operating systems" },
  { "osirrox",	"Create, load, manipulate ISO 9660 filesystem images" },
  { "ownership",	"Compaq ownership tag retriever" },
  { "p11-kit",	"Tool for operating on configured PKCS#11 modules" },
  { "pager",	"Display the contents of a file in a terminal" },
  { "pam-auth-update",	"Manage PAM configuration using packaged profiles" },
  { "pam_getenv",	"Get environment variables from /etc/environment" },
  { "pam_namespace_helper",	"Helper binary that creates home directories" },
  { "pam_timestamp_check",	"Check to see if the default timestamp is valid" },
  { "paper",	"Print paper size information" },
  { "paperconfig",	"Configure the system default paper size" },
  { "papers",	"GNOME document viewer" },
  { "papers-previewer",	"Show a printing preview of PDF and DjVu documents" },
  { "papers-thumbnailer",	"Create png thumbnails from PDF" },
  { "partprobe",	"Inform the OS of partition table changes" },
  { "partx",	"Tell the kernel about the presence and numbering of on-disk partitions" },
  { "pccardctl",	"PCMCIA card control utility" },
  { "pcilmr",	"Margin PCIe Links" },
  { "pdb3",	"Python debugger" },
  { "pdb3.14",	"Python debugger" },
  { "pdf2ps",	"Ghostscript PDF to PostScript translator" },
  { "pdfattach",	"Portable Document Format (PDF) document embedded file creator" },
  { "pdfdetach",	"Portable Document Format (PDF) document embedded file extractor" },
  { "pdffonts",	"Portable Document Format (PDF) font analyzer" },
  { "pdfimages",	"Portable Document Format (PDF) image extractor" },
  { "pdfinfo",	"Portable Document Format (PDF) document information extractor" },
  { "pdfseparate",	"Portable Document Format (PDF) page extractor" },
  { "pdfsig",	"Portable Document Format (PDF) digital signatures tool" },
  { "pdftocairo",	"Portable Document Format (PDF) to PNG/JPEG/TIFF/PDF/PS/EPS/SVG using cairo" },
  { "pdftohtml",	"Program to convert PDF files into HTML" },
  { "pdftoppm",	"Portable Document Format (PDF) to Portable Pixmap (PPM) converter" },
  { "pdftops",	"Portable Document Format (PDF) to PostScript converter" },
  { "pdftotext",	"Portable Document Format (PDF) to text converter" },
  { "pdfunite",	"Portable Document Format (PDF) page merger" },
  { "peekfd",	"Peek at file descriptors of running processes" },
  { "perf",	"Performance analysis tools for Linux" },
  { "perl5.40-x86_64-linux-gnu",	"Perl 5 language interpreter" },
  { "perl5.40.1",	"Perl 5 language interpreter" },
  { "perlbug",	"How to submit bug reports on Perl" },
  { "perlcalls-bpfcc",	"Summarize method calls from high-level languages and Linux syscalls" },
  { "perlflow-bpfcc",	"Print a flow graph of method calls in high-level languages" },
  { "perli11ndoc",	"View documentation of installed libraries bound using Glib::Object::Introspection" },
  { "perlivp",	"Perl Installation Verification Procedure" },
  { "perlstat-bpfcc",	"Activity stats from high-level languages" },
  { "perlthanks",	"How to submit bug reports on Perl" },
  { "pf2afm",	"Make an AFM file from Postscript (PFB/PFA/PFM) font files using ghostscript" },
  { "pfbtopfa",	"Convert Postscript .pfb fonts to .pfa format using ghostscript" },
  { "photorec",	"Recover lost files from harddisk, digital camera and cdrom" },
  { "phpcalls-bpfcc",	"Summarize method calls from high-level languages and Linux syscalls" },
  { "phpflow-bpfcc",	"Print a flow graph of method calls in high-level languages" },
  { "phpstat-bpfcc",	"Activity stats from high-level languages" },
  { "pic",	"Compile pictures for troff or TeX" },
  { "pico",	"Nano's ANOther text editor, inspired by Pico" },
  { "piconv",	"- iconv(1), reinvented in perl" },
  { "pidpersec-bpfcc",	"Count new processes (via fork())" },
  { "pidpersec.bt",	"Count new processes (via fork())" },
  { "pidstat",	"Report statistics for Linux tasks" },
  { "pidwait",	"Look up, signal, or wait for processes based on name" },
  { "pinentry",	"PIN or pass-phrase entry dialog for GnuPG" },
  { "pinentry-curses",	"PIN or pass-phrase entry dialog for GnuPG" },
  { "pinentry-gnome3",	"PIN or pass-phrase entry dialog for GnuPG" },
  { "pinentry-x11",	"PIN or pass-phrase entry dialog for GnuPG" },
  { "ping4",	"Send ICMP ECHO_REQUEST to network hosts" },
  { "ping6",	"Send ICMP ECHO_REQUEST to network hosts" },
  { "pipewire",	"PipeWire media server" },
  { "pipewire-aes67",	"PipeWire media server" },
  { "pipewire-avb",	"PipeWire media server" },
  { "pipewire-pulse",	"PipeWire PulseAudio replacement" },
  { "pkaction",	"Get details about a registered action" },
  { "pkcheck",	"Check whether a process is authorized" },
  { "pkexec",	"Execute a command as another user" },
  { "pkg-config",	"System for configuring build dependency information" },
  { "pkgcli",	"Command-line client for PackageKit" },
  { "pkttyagent",	"Textual authentication helper" },
  { "pl2pm",	"Rough tool to translate Perl4 .pl files to Perl5 .pm modules" },
  { "pldd",	"Display dynamic shared objects linked into a process" },
  { "plog",	"Starts up, shuts down or lists the log of PPP connections" },
  { "plymouth",	"Send commands to plymouthd" },
  { "plymouthd",	"Plymouth daemon" },
  { "pnm2ppa",	"Convert portable anymap (PNM) images to HP's PPA printer format" },
  { "pod2html",	"Convert .pod files to .html files" },
  { "pod2man",	"Convert POD data to formatted *roff input" },
  { "pod2text",	"Convert POD data to formatted ASCII text" },
  { "pod2usage",	"Print usage messages from embedded pod docs in files" },
  { "podchecker",	"Check the syntax of POD format documentation files" },
  { "poff",	"Starts up, shuts down or lists the log of PPP connections" },
  { "pon",	"Starts up, shuts down or lists the log of PPP connections" },
  { "POST",	"Simple command line user agent" },
  { "poweroff",	"Power off, reboot, or halt the machine" },
  { "powerprofilesctl",	"Command line utility to control Power Profiles Daemon" },
  { "ppchcalls-bpfcc",	"Summarize ppc hcall counts and latencies" },
  { "ppdc",	"Cups ppd compiler" },
  { "ppdhtml",	"Cups html summary generator" },
  { "ppdi",	"Import ppd files" },
  { "ppdmerge",	"Merge ppd files" },
  { "ppdpo",	"Ppd message catalog generator" },
  { "pppd",	"Point-to-Point Protocol Daemon" },
  { "pppdump",	"Convert PPP record file to readable format" },
  { "pppoe-discovery",	"Perform PPPoE discovery" },
  { "pppstats",	"Print PPP statistics" },
  { "pptp",	"PPTP driver" },
  { "pptpsetup",	"Point-to-Point Tunneling Protocol setup" },
  { "pr",	"Paginate or columnate FILE(s) for printing" },
  { "precat",	"Prefix delta compressor for Aspell" },
  { "preconv",	"Prepare files for typesetting with groff" },
  { "preunzip",	"Prefix delta compressor for Aspell" },
  { "prezip",	"Prefix delta compressor for Aspell" },
  { "prezip-bin",	"Prefix zip delta word list compressor/decompressor" },
  { "printafm",	"Print the metrics from a Postscript font in AFM format" },
  { "printer-profile",	"Profile using X-Rite ColorMunki and Argyll CMS" },
  { "prlimit",	"Get and set process resource limits" },
  { "pro",	"Manage Ubuntu Pro services from Canonical" },
  { "profile-bpfcc",	"Profile CPU usage by sampling stack traces" },
  { "prove",	"Run tests through a TAP harness" },
  { "proxy",	"Libproxy test tool" },
  { "prtstat",	"Print statistics of a process" },
  { "ps2ascii",	"Ghostscript translator from PostScript or PDF to text" },
  { "ps2epsi",	"Generate conforming Encapsulated PostScript" },
  { "ps2pdf",	"Convert PostScript to PDF using ghostscript" },
  { "ps2pdf12",	"Convert PostScript to PDF 1.2 (Acrobat 3-and-later compatible) using ghostscript" },
  { "ps2pdf13",	"Convert PostScript to PDF 1.3 (Acrobat 4-and-later compatible) using ghostscript" },
  { "ps2pdf14",	"Convert PostScript to PDF 1.4 (Acrobat 5-and-later compatible) using ghostscript" },
  { "ps2pdfwr",	"Convert PostScript to PDF without specifying CompatibilityLevel, using ghostscript" },
  { "ps2ps",	"Ghostscript PostScript 'distiller'" },
  { "psfaddtable",	"Add a Unicode character table to a console font" },
  { "psfgettable",	"Extract the embedded Unicode character table from a console font" },
  { "psfstriptable",	"Remove the embedded Unicode character table from a console font" },
  { "psfxtable",	"Handle Unicode character tables for console fonts" },
  { "psicc",	"Little cms PostScript converter" },
  { "pslog",	"Report current logs path of a process" },
  { "pstree.x11",	"Display a tree of processes" },
  { "ptar",	"Tar-like program written in perl" },
  { "ptardiff",	"Program that diffs an extracted archive against an unextracted one" },
  { "ptargrep",	"Apply pattern matching to the contents of files in a tar archive" },
  { "ptx",	"Produce a permuted index of file contents" },
  { "ptyxis",	"Container-oriented terminal" },
  { "pw-cat",	"Play and record media with PipeWire" },
  { "pw-cli",	"PipeWire Command Line Interface" },
  { "pw-config",	"Debug PipeWire Config parsing" },
  { "pw-container",	"PipeWire container utility" },
  { "pw-dot",	"PipeWire dot graph dump" },
  { "pw-dsdplay",	"Play and record media with PipeWire" },
  { "pw-dump",	"PipeWire state dumper" },
  { "pw-encplay",	"Play and record media with PipeWire" },
  { "pw-link",	"PipeWire Link Command" },
  { "pw-loopback",	"PipeWire loopback client" },
  { "pw-metadata",	"PipeWire metadata" },
  { "pw-mididump",	"PipeWire MIDI dump" },
  { "pw-midiplay",	"Play and record media with PipeWire" },
  { "pw-midirecord",	"Play and record media with PipeWire" },
  { "pw-mon",	"PipeWire monitor" },
  { "pw-play",	"Play and record media with PipeWire" },
  { "pw-profiler",	"PipeWire profiler" },
  { "pw-record",	"Play and record media with PipeWire" },
  { "pw-reserve",	"PipeWire device reservation utility" },
  { "pw-top",	"PipeWire process viewer" },
  { "pwconv",	"Convert to and from shadow passwords and groups" },
  { "pwdx",	"Report current working directory of a process" },
  { "pwhistory_helper",	"Helper binary that transfers password hashes from passwd or shadow" },
  { "pwunconv",	"Convert to and from shadow passwords and groups" },
  { "py3clean",	"Removes .pyc and .pyo files" },
  { "py3compile",	"Byte compile Python 3 source files" },
  { "py3versions",	"Print python3 version information" },
  { "pydoc3",	"Python documentation tool" },
  { "pydoc3.14",	"Python documentation tool" },
  { "pygettext3",	"Python equivalent of xgettext" },
  { "pygettext3.14",	"Python equivalent of xgettext" },
  { "pygmentize",	"Highlights the input file" },
  { "python3.14",	"Interpreted, interactive, object-oriented programming language" },
  { "pythoncalls-bpfcc",	"Summarize method calls from high-level languages and Linux syscalls" },
  { "pythonflow-bpfcc",	"Print a flow graph of method calls in high-level languages" },
  { "pythongc-bpfcc",	"Trace garbage collection events in high-level languages" },
  { "pythonstat-bpfcc",	"Activity stats from high-level languages" },
  { "pzstd",	"Parallelized Zstandard compression, a la pigz" },
  { "qemu-io",	"QEMU Disk exerciser" },
  { "qemu-nbd",	"QEMU Disk Network Block Device Server" },
  { "qemu-pr-helper",	"QEMU persistent reservation helper" },
  { "qemu-storage-daemon",	"QEMU storage daemon" },
  { "qemu-system-amd64",	"QEMU User Documentation" },
  { "qemu-system-i386",	"QEMU User Documentation" },
  { "qemu-system-x86_64",	"QEMU User Documentation" },
  { "qemu-system-x86_64-microvm",	"QEMU User Documentation" },
  { "qemu-system-x86_64-spice",	"Compatibility names for qemu-system-x86_64" },
  { "qmi-firmware-update",	"Update firmware in QMI devices" },
  { "qmi-network",	"Simple network management of QMI devices" },
  { "qmicli",	"Control QMI devices" },
  { "qpdldecode",	"Decode a QPDL stream into human readable form" },
  { "qvlc",	"VLC media player" },
  { "ranlib",	"Generate an index to an archive" },
  { "rbash",	"Restricted bash, see bash" },
  { "rctest",	"RFCOMM testing" },
  { "rdma",	"RDMA tool" },
  { "rdmaucma-bpfcc",	"Trace RDMA Userspace Connection Manager Access Event" },
  { "rdmsr",	"Tool for reading CPU machine specific registers" },
  { "readahead-bpfcc",	"Show performance of read-ahead cache" },
  { "readarray",	"Read lines into array" },
  { "readprofile",	"Read kernel profiling information" },
  { "red",	"Line-oriented text editor" },
  { "remmina",	"Remmina the GTK+ Remote Desktop Client" },
  { "remmina-file-wrapper",	"Access remote desktops with Remmina" },
  { "remmina-gnome",	"Script file to start common GNOME Shell interfaces" },
  { "remove-default-ispell",	"Remove default ispell dictionary" },
  { "remove-default-wordlist",	"Remove default wordlist" },
  { "remove-shell",	"Remove shells from the list of valid login shells" },
  { "reset",	"Initialize or reset terminal state" },
  { "reset-trace-bpfcc",	"Reset the state of tracing" },
  { "resizecons",	"Change kernel idea of the console size" },
  { "resources",	"Keep an eye on system resources" },
  { "restic",	"Backup and restore files" },
  { "rfcomm",	"RFCOMM configuration utility" },
  { "rg",	"Search files with ripgrep" },
  { "rgrep",	"Print lines that match patterns" },
  { "rhythmbox",	"Music player and library for tagged files using GStreamer" },
  { "rhythmbox-client",	"Controls a running instance of rhythmbox" },
  { "rmt",	"Remote magnetic tape server" },
  { "rmt-tar",	"Remote magnetic tape server" },
  { "rnano",	"Restricted nano" },
  { "routel",	"List routes with pretty output format" },
  { "rpcgen",	"RPC protocol compiler" },
  { "rrsync",	"Script to setup restricted rsync users via ssh logins" },
  { "rsync-ssl",	"Helper script for connecting to an ssl rsync daemon" },
  { "rsyslogd",	"Reliable and extended syslogd" },
  { "rtacct",	"Network statistics tools" },
  { "rtcwake",	"Enter a system sleep state until specified wakeup time" },
  { "rtkitctl",	"Realtime Policy and Watchdog daemon control" },
  { "rtmon",	"Listens to and monitors RTnetlink" },
  { "rtstat",	"Unified linux network statistics" },
  { "rubycalls-bpfcc",	"Summarize method calls from high-level languages and Linux syscalls" },
  { "rubyflow-bpfcc",	"Print a flow graph of method calls in high-level languages" },
  { "rubygc-bpfcc",	"Trace garbage collection events in high-level languages" },
  { "rubyobjnew-bpfcc",	"Summarize object allocations in high-level languages" },
  { "rubystat-bpfcc",	"Activity stats from high-level languages" },
  { "run-parts",	"Run scripts or programs in a directory" },
  { "run-with-aspell",	"Script to help use GNU Aspell as an ispell replacement" },
  { "run0",	"Elevate privileges" },
  { "runcon",	"Run command with specified security context under SELinux enabled systems" },
  { "runqlat-bpfcc",	"Run queue (scheduler) latency as a histogram" },
  { "runqlat.bt",	"CPU scheduler run queue latency as a histogram" },
  { "runqlen-bpfcc",	"Scheduler run queue length as a histogram" },
  { "runqlen.bt",	"CPU scheduler run queue length as a histogram" },
  { "runqslower-bpfcc",	"Trace long process scheduling delays" },
  { "runuser",	"Run a command with substitute user and group ID" },
  { "rview",	"Vi IMproved, a programmer's text editor" },
  { "rvlc",	"VLC media player" },
  { "rygel",	"Collection of DLNA/UPnP AV services" },
  { "sadf",	"Display data collected by sar in multiple formats" },
  { "sane-find-scanner",	"Find SCSI and USB scanners and their device files" },
  { "saned",	"SANE network daemon" },
  { "sar.sysstat",	"Collect, report, or save system activity information" },
  { "savelog",	"Save a log file" },
  { "sbattach",	"UEFI secure boot detached signature tool" },
  { "sbkeysync",	"UEFI secure boot key synchronization tool" },
  { "sbsiglist",	"Create EFI_SIGNATURE_LIST signature databases" },
  { "sbsign",	"UEFI secure boot signing tool" },
  { "sbvarsign",	"UEFI authenticated variable signing tool" },
  { "sbverify",	"UEFI secure boot verification tool" },
  { "scalar",	"Tool for managing large Git repositories" },
  { "scanimage",	"Scan an image" },
  { "screendump",	"Dump the contents of a virtual console to stdout" },
  { "script",	"Make typescript of terminal session" },
  { "scriptlive",	"Re-run session typescripts, using timing information" },
  { "scriptreplay",	"Play back typescripts, using timing information" },
  { "sdiff",	"Side-by-side merge of file differences" },
  { "sdptool",	"Control and interrogate SDP servers" },
  { "seahorse",	"Passwords and Keys" },
  { "select",	"Build a menu from a word list" },
  { "select-default-ispell",	"Select default ispell dictionary" },
  { "select-default-iwrap",	"Selects the user default ispell dictionary for use with ispell-wrapper" },
  { "select-default-wordlist",	"Select default wordlist" },
  { "select-editor",	"Select your default sensible-editor from all installed editors" },
  { "sensible-browser",	"Sensible web browsing" },
  { "sensible-editor",	"Launch sensibly chosen text editor" },
  { "sensible-pager",	"Sensible paging" },
  { "sensible-terminal",	"Sensible terminal emulator" },
  { "sessreg",	"Manage utmpx/wtmpx entries for non-init clients" },
  { "set",	"Set shell options" },
  { "setarch",	"Change reported architecture in new program environment and/or set personality flags" },
  { "setcap",	"Set file capabilities" },
  { "setfont",	"Load EGA/VGA console screen font" },
  { "setkeycodes",	"Load kernel scancode-to-keycode mapping table entries" },
  { "setleds",	"Set the keyboard leds" },
  { "setlogcons",	"Send kernel messages to console N" },
  { "setmetamode",	"Define the keyboard meta key handling" },
  { "setpci",	"Configure PCI devices" },
  { "setpriv",	"Run a program with different Linux privilege settings" },
  { "setuids.bt",	"Trace setuid family of syscalls" },
  { "setupcon",	"Sets up the font and the keyboard on the console" },
  { "setvesablank",	"Turn VESA screen blanking on or off" },
  { "setvtrgb",	"Customize the console color map" },
  { "setxkbmap",	"Set the keyboard using the X Keyboard Extension" },
  { "sfdisk",	"Display or manipulate a disk partition table" },
  { "sgdisk",	"Command-line GUID partition table (GPT) manipulator for Linux and Unix" },
  { "sh",	"Command interpreter" },
  { "sha1sum",	"Print or check the SHA1 checksums" },
  { "sha224sum",	"Print or check the SHA224 checksums" },
  { "sha256sum",	"Print or check the SHA256 checksums" },
  { "sha384sum",	"Print or check the SHA384 checksums" },
  { "sha512sum",	"Print or check the SHA512 checksums" },
  { "shadowconfig",	"Turn shadow passwords" },
  { "shasum",	"Print or Check SHA Checksums" },
  { "shmsnoop-bpfcc",	"Trace System V shared memory syscalls" },
  { "shotwell",	"Digital photo manager" },
  { "showconsolefont",	"Show the current EGA/VGA console screen font" },
  { "showkey",	"Examine the codes sent by the keyboard" },
  { "showrgb",	"Display an rgb color-name database" },
  { "showtime",	"Watch without distraction" },
  { "simple-scan",	"Scanning utility" },
  { "size",	"List section sizes and total size of binary files" },
  { "slabratetop-bpfcc",	"Kernel SLAB/SLUB memory cache allocation rate top" },
  { "slxdecode",	"Decode a SLX stream into human readable form" },
  { "snapshot",	"Take pictures and videos" },
  { "soelim",	"Recursively interpolate source requests in roff or other text files" },
  { "sofdsnoop-bpfcc",	"Traces FDs passed by sockets" },
  { "soffice",	"LibreOffice office suite" },
  { "softirqs-bpfcc",	"Measure soft IRQ (soft interrupt) event time" },
  { "solisten-bpfcc",	"Trace listening socket" },
  { "spa-acp-tool",	"PipeWire ALSA profile debugging utility" },
  { "spa-inspect",	"PipeWire SPA plugin information utility" },
  { "spa-json-dump",	"SPA JSON to JSON converter" },
  { "spa-monitor",	"PipeWire SPA device debugging utility" },
  { "spa-resample",	"PipeWire resampler debugging utility" },
  { "spd-conf",	"Configure Speech Dispatcher and diagnose problems" },
  { "spd-say",	"Send text-to-speech output request to speech-dispatcher" },
  { "speaker-test",	"Command-line speaker test tone generator for ALSA" },
  { "speech-dispatcher",	"Speech synthesis daemon" },
  { "spice-vdagent",	"Spice guest agent X11 session agent" },
  { "spice-vdagentd",	"Spice guest agent daemon" },
  { "splain",	"Produce verbose warning diagnostics" },
  { "splitfont",	"Extract characters from an ISO-type font" },
  { "sqfscat",	"Tool to cat files from a squashfs filesystem to stdout" },
  { "sqfstar",	"Tool to create a squashfs filesystem from a tar archive" },
  { "ssh-add",	"Adds private key identities to the OpenSSH authentication agent" },
  { "ssh-agent",	"OpenSSH authentication agent" },
  { "ssh-argv0",	"Replaces the old ssh command-name as hostname handling" },
  { "ssh-copy-id",	"Use locally available keys to authorise logins on a remote machine" },
  { "ssh-keyscan",	"Gather SSH public keys from servers" },
  { "ssllatency.bt",	"Show SSL/TLS handshake latency histogram" },
  { "sslsniff-bpfcc",	"Print data passed to OpenSSL, GnuTLS or NSS" },
  { "sslsnoop.bt",	"Show SSL/TLS handshake events" },
  { "sss_ssh_authorizedkeys",	"Get OpenSSH authorized keys" },
  { "sss_ssh_knownhosts",	"Get OpenSSH known hosts public keys" },
  { "sssd",	"System Security Services Daemon" },
  { "stackcount-bpfcc",	"Count function calls and their stack traces" },
  { "start-stop-daemon",	"Start and stop system daemon programs" },
  { "statsnoop-bpfcc",	"Trace stat() syscalls" },
  { "statsnoop.bt",	"Trace stat() syscalls" },
  { "stdbuf",	"Run COMMAND, with modified buffering operations for its standard streams" },
  { "steam",	"Application for managing and playing games on Steam" },
  { "strace-log-merge",	"Merge strace -ff -tt output" },
  { "streamzip",	"Create a zip file from stdin" },
  { "strip",	"Discard symbols and other data from object files" },
  { "stty",	"Print or change terminal characteristics" },
  { "su-rs",	"Run a shell or command as another user" },
  { "sudo-rs",	"Execute a command as another user" },
  { "sudo.ws",	"Execute a command as another user" },
  { "sudo_logsrvd",	"Sudo event and I/O log server" },
  { "sudo_sendlog.ws",	"Send sudo I/O log to log server" },
  { "sudoedit",	"Execute a command as another user" },
  { "sudoedit-rs",	"Execute a command as another user" },
  { "sudoreplay.ws",	"Replay sudo session logs" },
  { "sulogin",	"Single-user login" },
  { "sum",	"Checksum and count the blocks in a file" },
  { "suspend",	"Suspend the shell" },
  { "svlc",	"VLC media player" },
  { "swapin.bt",	"Count swapins by process" },
  { "sync",	"Synchronize cached writes to persistent storage" },
  { "syncsnoop-bpfcc",	"Trace sync() syscall" },
  { "syncsnoop.bt",	"Trace the sync() variety of syscalls" },
  { "syscount-bpfcc",	"Summarize syscall counts and latencies" },
  { "syscount.bt",	"Count system calls" },
  { "sysprof",	"System-wide Linux Profiler" },
  { "sysprof-cli",	"System-wide Linux Profiler" },
  { "systemd-ac-power",	"Report whether we are connected to an external power source" },
  { "systemd-analyze",	"Analyze and debug system manager" },
  { "systemd-ask-password",	"Query the user for a system password" },
  { "systemd-cat",	"Connect a pipeline or program's output with the journal" },
  { "systemd-cgls",	"Recursively show control group contents" },
  { "systemd-cgtop",	"Show top control groups by their resource usage" },
  { "systemd-confext",	"Activates System Extension Images" },
  { "systemd-creds",	"Lists, shows, encrypts and decrypts service credentials" },
  { "systemd-cryptenroll",	"Enroll PKCS#11, FIDO2, TPM2 token/devices to LUKS2 encrypted volumes" },
  { "systemd-cryptsetup",	"Full disk decryption logic" },
  { "systemd-delta",	"Find overridden configuration files" },
  { "systemd-detect-virt",	"Detect execution in a virtualized environment" },
  { "systemd-escape",	"Escape strings for usage in systemd unit names" },
  { "systemd-firstboot",	"Initialize basic system settings on or before the first boot-up" },
  { "systemd-hwdb",	"Hardware database management tool" },
  { "systemd-id128",	"Generate and print sd-128 identifiers" },
  { "systemd-inhibit",	"Execute a program with an inhibition lock taken" },
  { "systemd-machine-id-setup",	"Initialize the machine ID in /etc/machine-id" },
  { "systemd-mount",	"Establish and destroy transient mount or auto-mount points" },
  { "systemd-mute-console",	"Temporarily mute kernel log output and service manager status output" },
  { "systemd-notify",	"Notify service manager about start-up completion and other daemon status changes" },
  { "systemd-path",	"List and query system and user paths" },
  { "systemd-pty-forward",	"Run a command with a custom terminal background color or title" },
  { "systemd-run",	"Run programs in transient scope units" },
  { "systemd-socket-activate",	"Test socket activation of daemons" },
  { "systemd-stdio-bridge",	"D-Bus proxy" },
  { "systemd-sysext",	"Activates System Extension Images" },
  { "systemd-sysusers",	"Allocate system users and groups" },
  { "systemd-tmpfiles",	"Create, delete" },
  { "systemd-tty-ask-password-agent",	"List or process pending systemd password requests" },
  { "systemd-umount",	"Establish and destroy transient mount or auto-mount points" },
  { "systemd-vpick",	"Resolve paths to '.v/' versioned directories" },
  { "tabs",	"Set terminal tab stops" },
  { "tarcat",	"Concatenates the pieces of a GNU tar multi-volume archive" },
  { "tbl",	"Prepare tables for groff documents" },
  { "tclcalls-bpfcc",	"Summarize method calls from high-level languages and Linux syscalls" },
  { "tclflow-bpfcc",	"Print a flow graph of method calls in high-level languages" },
  { "tclobjnew-bpfcc",	"Summarize object allocations in high-level languages" },
  { "tclsh8.6",	"Simple shell containing Tcl interpreter" },
  { "tclstat-bpfcc",	"Activity stats from high-level languages" },
  { "tcpaccept-bpfcc",	"Trace TCP passive connections (accept())" },
  { "tcpaccept.bt",	"Trace TCP passive connections (accept())" },
  { "tcpcong-bpfcc",	"Measure tcp congestion state duration" },
  { "tcpconnect-bpfcc",	"Trace TCP active connections (connect())" },
  { "tcpconnect.bt",	"Trace TCP active connections (connect())" },
  { "tcpconnlat-bpfcc",	"Trace TCP active connection latency" },
  { "tcpdrop-bpfcc",	"Trace kernel-based TCP packet drops with details" },
  { "tcpdrop.bt",	"Trace kernel-based TCP packet drops with details" },
  { "tcplife-bpfcc",	"Trace TCP sessions and summarize lifespan" },
  { "tcplife.bt",	"Trace TCP session lifespans with connection details" },
  { "tcpretrans-bpfcc",	"Trace or count TCP retransmits and TLPs" },
  { "tcpretrans.bt",	"Trace or count TCP retransmits" },
  { "tcprtt-bpfcc",	"Trace TCP RTT of established connections" },
  { "tcpstates-bpfcc",	"Trace TCP session state changes with durations" },
  { "tcpsubnet-bpfcc",	"Summarize and aggregate IPv4 TCP traffic by subnet" },
  { "tcpsynbl-bpfcc",	"Show the TCP SYN backlog as a histogram" },
  { "tcpsynbl.bt",	"Show the TCP SYN backlog as a histogram" },
  { "tcptop-bpfcc",	"Summarize TCP send/recv throughput by host" },
  { "tcptracer-bpfcc",	"Trace TCP established connections" },
  { "tecla",	"Preview keyboard layouts" },
  { "tempfile",	"Create a temporary file in a safe manner" },
  { "testdisk",	"Scan and repair disk partitions" },
  { "then",	"Branch taken when the test succeeds" },
  { "thermald",	"Start Linux thermal daemon" },
  { "threadsnoop-bpfcc",	"Trace thread creation via pthread_create()" },
  { "threadsnoop.bt",	"Trace thread creation via pthread_create()" },
  { "thunderbird",	"Send and receive mail with Thunderbird" },
  { "tic",	"Compile terminal descriptions for terminfo or termcap" },
  { "tificc",	"Little cms ICC profile applier for TIFF" },
  { "times",	"Get process times" },
  { "tipc",	"TIPC configuration and management tool" },
  { "tnftp",	"Internet file transfer program" },
  { "toe",	"List table of entries of terminfo terminal types" },
  { "tplist-bpfcc",	"Display kernel tracepoints or USDT probes and their formats" },
  { "trace-bpfcc",	"Trace a function and print its arguments or return value" },
  { "trace-cmd",	"Interacts with Ftrace Linux kernel internal tracer" },
  { "tracepath",	"Traces path to a network host discovering MTU along this path" },
  { "transicc",	"Little cms ColorSpace conversion calculator" },
  { "transmission-gtk",	"Bittorrent client" },
  { "trap",	"Catch signals" },
  { "troff",	"Roff typesetter and document formatter" },
  { "trust",	"Tool for operating on the trust policy store" },
  { "ttysnoop-bpfcc",	"Watch output from a tty or pts device" },
  { "tune.exfat",	"Adjust tunable filesystem parameters on an exFAT filesystem" },
  { "turbostat",	"Report processor frequency and idle statistics" },
  { "typeset",	"Declare variables" },
  { "ua",	"Manage Ubuntu Pro services from Canonical" },
  { "ubuntu-advantage",	"Manage Ubuntu Pro services from Canonical" },
  { "ubuntu-bug",	"File a bug report using Apport" },
  { "ubuntu-distro-info",	"Provides information about Ubuntu's distributions" },
  { "ubuntu-insights",	"Collect and share anonymous system insights" },
  { "ubuntu-report",	"Report metrics from your system, install and upgrades" },
  { "ucalls",	"Summarize method calls from high-level languages and Linux syscalls" },
  { "ucf",	"Update Configuration File: preserve user changes in configuration files" },
  { "ucfq",	"Query ucf database" },
  { "ucfr",	"Update Configuration File Registry: associate packages with configuration files" },
  { "uclampset",	"Manipulate the utilization clamping attributes of the system or a process" },
  { "ucs2any",	"Generate BDF fonts containing subsets of ISO 10646-1 codepoints" },
  { "udisksctl",	"Udisks command line tool" },
  { "uflow",	"Print a flow graph of method calls in high-level languages" },
  { "ugc",	"Trace garbage collection events in high-level languages" },
  { "ul",	"Do underlining" },
  { "umax_pp",	"SANE backend for Umax Astra parallel port flatbed scanners" },
  { "umount.udisks2",	"Unmount file systems that have been mounted by UDisks2" },
  { "unattended-upgrades",	"Automatic installation of security (and other) upgrades" },
  { "uncompress",	"Compress or expand files" },
  { "undump.bt",	"Catch UNIX domain socket packages" },
  { "unicode_start",	"Put keyboard and console in unicode mode" },
  { "unicode_stop",	"Revert keyboard and console from unicode mode" },
  { "unix_chkpwd",	"Helper binary that verifies the password of the current user" },
  { "unix_update",	"Helper binary that updates the password of a given user" },
  { "unlink",	"Unlink the file at FILE" },
  { "unlzma",	"Compress or decompress .xz and .lzma files" },
  { "unmkinitramfs",	"Extract content from an initramfs image" },
  { "unopkg",	"LibreOffice Extension Manager" },
  { "unsquashfs",	"Tool to uncompress, extract and list squashfs filesystems" },
  { "until",	"Loop while a condition fails" },
  { "unzipsfx",	"Self-extracting stub for prepending to ZIP archives" },
  { "unzstd",	"Compress or decompress .zst files" },
  { "uobjnew",	"Summarize object allocations in high-level languages" },
  { "update-catalog",	"Create or update entry in SGML catalog file" },
  { "update-cracklib",	"Regenerate cracklib dictionary" },
  { "update-default-aspell",	"Rebuild aspell database and emacsen stuff" },
  { "update-default-ispell",	"Update default ispell dictionary" },
  { "update-default-wordlist",	"Update default wordlist" },
  { "update-dictcommon-aspell",	"Rebuild aspell database and emacsen stuff" },
  { "update-dictcommon-hunspell",	"Rebuild hunspell database and emacsen stuff" },
  { "update-fonts-alias",	"Compile fonts.alias files" },
  { "update-fonts-dir",	"Compile fonts.dir files" },
  { "update-fonts-scale",	"Generate fonts.scale files" },
  { "update-grub2",	"Stub for grub-mkconfig" },
  { "update-icon-caches",	"Update wrapper script for the icon caches" },
  { "update-ieee-data",	"Update data files from IEEE Standards Association such as the OUI" },
  { "update-inetd",	"Create, remove, enable or disable entry /etc/inetd.conf" },
  { "update-info-dir",	"Update or create index file from all installed info files" },
  { "update-mime-database",	"Program to build the Shared MIME-Info database cache" },
  { "update-passwd",	"Safely update /etc/passwd, /etc/shadow and /etc/group" },
  { "update-pciids",	"Download new version of the PCI ID list" },
  { "update-shells",	"Update the list of valid login shells" },
  { "update-xmlcatalog",	"Maintain XML catalog files" },
  { "upower",	"UPower command line tool" },
  { "usb-creator-gtk",	"Ubuntu startup disk creation tool for Gtk+" },
  { "usb-devices",	"Print USB device details" },
  { "usb_modeswitch",	"Control the mode of 'multi-state' USB devices" },
  { "usb_modeswitch_dispatcher",	"Linux wrapper for usb_modeswitch" },
  { "usb_printerid",	"Prints the ID of the printer on a USB port" },
  { "usbhid-dump",	"Dump USB HID device report descriptors and streams" },
  { "usbip",	"Manage USB/IP devices" },
  { "usbipd",	"USB/IP server daemon" },
  { "usbmuxd",	"Expose a socket to multiplex connections from and to iOS devices" },
  { "usbreset",	"Send a USB port reset to a USB device" },
  { "user-session-migration",	"Migrate in-session user data" },
  { "users",	"Print the user names of users currently logged" },
  { "ustat",	"Activity stats from high-level languages" },
  { "uthreads",	"Trace thread creation events in Java or pthreads" },
  { "uuidd",	"UUID generation daemon" },
  { "uuidparse",	"Utility to parse unique identifiers" },
  { "validlocale",	"Test if a given locale is available" },
  { "varlinkctl",	"Introspect with and invoke Varlink services" },
  { "vcstime",	"Show time in upper right hand corner of the console screen" },
  { "vdpa",	"Vdpa management tool" },
  { "vfscount-bpfcc",	"Count VFS calls ('vfs_*')" },
  { "vfscount.bt",	"Count VFS calls ('vfs_*')" },
  { "vfsstat-bpfcc",	"Statistics for some common VFS calls" },
  { "vfsstat.bt",	"Count key VFS calls" },
  { "view",	"Vi IMproved, a programmer's text editor" },
  { "viewres",	"Graphical class browser for Xt" },
  { "vigr",	"Edit the password, group, shadow-password or shadow-group file" },
  { "vipw",	"Edit the password, group, shadow-password or shadow-group file" },
  { "virgl_test_server",	"Rendering server for separating OpenGL clients from host hardware" },
  { "virtiostat-bpfcc",	"Trace VIRTIO devices input/output statistics" },
  { "visudo",	"Safely edit the sudoers file" },
  { "visudo-rs",	"Safely edit the sudoers file" },
  { "visudo.ws",	"Edit the sudoers file" },
  { "vlc",	"VLC media player" },
  { "vlc-wrapper",	"Wrapper to drop privileges with VLC" },
  { "vmcore-dmesg",	"Extract the dmesg from a vmcore" },
  { "vpddecode",	"VPD structure decoder" },
  { "vstp",	"VisioBraille file transferring" },
  { "wakeuptime-bpfcc",	"Summarize sleep to wakeup time by waker kernel stack" },
  { "watchgnupg",	"Read and print logs from a socket" },
  { "wcurl",	"Simple wrapper around curl to easily download files" },
  { "which.debianutils",	"Locate a command" },
  { "while",	"Loop while a condition holds" },
  { "whiptail",	"Display dialog boxes from shell scripts" },
  { "wireplumber",	"PipeWire session manager" },
  { "word-list-compress",	"Word list compressor/decompressor for GNU Aspell" },
  { "wpa_action",	"Wpa_cli action script" },
  { "wpa_cli",	"WPA command line client" },
  { "wpa_passphrase",	"Generate a WPA PSK from an ASCII passphrase for a SSID" },
  { "wpa_supplicant",	"Wi-Fi Protected Access client and IEEE 802.1X supplicant" },
  { "wpctl",	"Control WirePlumber" },
  { "wpexec",	"Run a WirePlumber script" },
  { "wqlat-bpfcc",	"Summarize kernel workqueue latency as a histogram" },
  { "writeback.bt",	"Trace file system writeback events with details" },
  { "wrmsr",	"Tool for writing CPU machine specific registers" },
  { "wsdd",	"Web Service Discovery host and client daemon" },
  { "x-session-manager",	"Start the GNOME desktop environment" },
  { "x-terminal-emulator",	"Container-oriented terminal" },
  { "x86_64",	"Change reported architecture in new program environment and/or set personality flags" },
  { "x86_64-linux-gnu-addr2line",	"Convert addresses or symbol+offset into file names and line numbers" },
  { "x86_64-linux-gnu-ar",	"Create, modify" },
  { "x86_64-linux-gnu-as",	"Portable GNU assembler" },
  { "x86_64-linux-gnu-c++filt",	"Demangle C++ and Java symbols" },
  { "x86_64-linux-gnu-cpp",	"C Preprocessor" },
  { "x86_64-linux-gnu-cpp-15",	"C Preprocessor" },
  { "x86_64-linux-gnu-elfedit",	"Update ELF header and program property of ELF files" },
  { "x86_64-linux-gnu-g++",	"Project C and C++ compiler" },
  { "x86_64-linux-gnu-g++-15",	"Project C and C++ compiler" },
  { "x86_64-linux-gnu-gcc",	"Project C and C++ compiler" },
  { "x86_64-linux-gnu-gcc-15",	"Project C and C++ compiler" },
  { "x86_64-linux-gnu-gcc-ar",	"Wrapper around ar adding the --plugin option" },
  { "x86_64-linux-gnu-gcc-ar-15",	"Wrapper around ar adding the --plugin option" },
  { "x86_64-linux-gnu-gcc-nm",	"Wrapper around nm adding the --plugin option" },
  { "x86_64-linux-gnu-gcc-nm-15",	"Wrapper around nm adding the --plugin option" },
  { "x86_64-linux-gnu-gcc-ranlib",	"Wrapper around ranlib adding the --plugin option" },
  { "x86_64-linux-gnu-gcc-ranlib-15",	"Wrapper around ranlib adding the --plugin option" },
  { "x86_64-linux-gnu-gcov",	"Coverage testing tool" },
  { "x86_64-linux-gnu-gcov-15",	"Coverage testing tool" },
  { "x86_64-linux-gnu-gcov-dump",	"Offline gcda and gcno profile dump tool" },
  { "x86_64-linux-gnu-gcov-dump-15",	"Offline gcda and gcno profile dump tool" },
  { "x86_64-linux-gnu-gcov-tool",	"Offline gcda profile processing tool" },
  { "x86_64-linux-gnu-gcov-tool-15",	"Offline gcda profile processing tool" },
  { "x86_64-linux-gnu-gprof",	"Display call graph profile data" },
  { "x86_64-linux-gnu-ld",	"GNU linker" },
  { "x86_64-linux-gnu-ld.bfd",	"GNU linker" },
  { "x86_64-linux-gnu-lto-dump",	"Tool for dumping LTO object files" },
  { "x86_64-linux-gnu-lto-dump-15",	"Tool for dumping LTO object files" },
  { "x86_64-linux-gnu-nm",	"List symbols from object files" },
  { "x86_64-linux-gnu-objcopy",	"Copy and translate object files" },
  { "x86_64-linux-gnu-objdump",	"Display information from object files" },
  { "x86_64-linux-gnu-ranlib",	"Generate an index to an archive" },
  { "x86_64-linux-gnu-readelf",	"Display information about ELF files" },
  { "x86_64-linux-gnu-size",	"List section sizes and total size of binary files" },
  { "x86_64-linux-gnu-strings",	"Print the sequences of printable characters in files" },
  { "x86_64-linux-gnu-strip",	"Discard symbols and other data from object files" },
  { "x86_energy_perf_policy",	"Manage Energy vs" },
  { "xauth",	"X authority file utility" },
  { "xbrlapi",	"X11 BrlAPI helper for Linux/Unix" },
  { "xcmsdb",	"Device Color Characterization utility for X Color Management System" },
  { "xdg-dbus-proxy",	"D-Bus proxy" },
  { "xdg-desktop-icon",	"Command line tool for (un)installing icons to the desktop" },
  { "xdg-desktop-menu",	"Command line tool for (un)installing desktop menu items" },
  { "xdg-email",	"Command line tool for sending mail using the user's preferred e-mail composer" },
  { "xdg-icon-resource",	"Command line tool for (un)installing icon resources" },
  { "xdg-mime",	"Command line tool for querying information about file type handling" },
  { "xdg-screensaver",	"Command line tool for controlling the screensaver" },
  { "xdg-settings",	"Get various settings from the desktop environment" },
  { "xdg-terminal-exec",	"Default Terminal Execution Utility" },
  { "xdg-user-dir",	"Find an XDG user dir" },
  { "xdg-user-dirs-gtk-update",	"Update common folders names to match current locale" },
  { "xdg-user-dirs-update",	"Update XDG user dir configuration" },
  { "xdpyinfo",	"Display information utility for X" },
  { "xdriinfo",	"Query configuration information of DRI drivers" },
  { "xev",	"Print contents of X events" },
  { "xfd",	"Display all the characters in an X font" },
  { "xfontsel",	"Point and click selection of X11 font names" },
  { "xfreerdp",	"FreeRDP X11 client" },
  { "xfsdist-bpfcc",	"Summarize XFS operation latency" },
  { "xfsdist.bt",	"Summarize XFS operation latency" },
  { "xfsslower-bpfcc",	"Trace slow xfs file operations, with per-event details" },
  { "xgamma",	"Alter a monitor's gamma correction through the X server" },
  { "xhost",	"Server access control program for X" },
  { "xkbbell",	"XKB extension user utility" },
  { "xkbcomp",	"Compile XKB keyboard description" },
  { "xkbevd",	"XKB event daemon" },
  { "xkbprint",	"Print an XKB keyboard description" },
  { "xkbvleds",	"XKB extension user utility" },
  { "xkbwatch",	"XKB extension user utility" },
  { "xkill",	"Kill a client by its X resource" },
  { "xlsatoms",	"List interned atoms defined on server" },
  { "xlsclients",	"List client applications running on a display" },
  { "xlsfonts",	"List fonts available to X server" },
  { "xmessage",	"Display a message or query in a window" },
  { "xmodmap",	"Utility for modifying keymaps and pointer button mappings in X" },
  { "xorrecord",	"Emulation of CD/DVD/BD program cdrecord by program xorriso" },
  { "xorriso",	"Create, load, manipulate ISO 9660 filesystem images" },
  { "xorrisofs",	"Emulation of ISO 9660 program mkisofs by program xorriso" },
  { "xprop",	"Property displayer for X" },
  { "xqxdecode",	"Decode a XQX stream into human readable form" },
  { "xrdb",	"X server resource database utility" },
  { "xrefresh",	"Refresh all or part of an X screen" },
  { "xset",	"User preference utility for X" },
  { "xsetmode",	"Set the mode for an X Input device" },
  { "xsetpointer",	"Set an X Input device as the main pointer" },
  { "xsetroot",	"Root window parameter setting utility for X" },
  { "xstdcmap",	"X standard colormap utility" },
  { "xsubpp",	"Compiler to convert Perl XS code into C code" },
  { "xtables-legacy-multi",	"Iptables using old getsockopt/setsockopt-based kernel api" },
  { "xtables-monitor",	"Show changes to rule set and trace-events" },
  { "xtables-nft-multi",	"Iptables using nftables kernel api" },
  { "xvidtune",	"Video mode tuner for Xorg" },
  { "xvinfo",	"Print out X-Video extension adaptor information" },
  { "Xwayland",	"X server for running X clients under Wayland" },
  { "xwininfo",	"Window information utility for X" },
  { "xzcat",	"Compress or decompress .xz and .lzma files" },
  { "xzcmp",	"Compare compressed files" },
  { "xzdiff",	"Compare compressed files" },
  { "xzegrep",	"Search possibly-compressed files for patterns" },
  { "xzfgrep",	"Search possibly-compressed files for patterns" },
  { "xzgrep",	"Search possibly-compressed files for patterns" },
  { "xzless",	"View xz or lzma compressed (text) files" },
  { "xzmore",	"View xz or lzma compressed (text) files" },
  { "yacc",	"Project parser generator" },
  { "yelp",	"Browse system documentation" },
  { "ypdomainname",	"Show or set the system's NIS/YP domain name" },
  { "zcmp",	"Compare compressed files" },
  { "zdiff",	"Compare compressed files" },
  { "zdump",	"Timezone dumper" },
  { "zegrep",	"Search possibly compressed files for a regular expression" },
  { "zfgrep",	"Search possibly compressed files for a regular expression" },
  { "zforce",	"Force a '.gz' extension on all gzip files" },
  { "zfsdist-bpfcc",	"Summarize ZFS operation latency" },
  { "zfsslower-bpfcc",	"Trace slow zfs file operations, with per-event details" },
  { "zgrep",	"Search possibly compressed files for a regular expression" },
  { "zic",	"Timezone compiler" },
  { "zipcloak",	"Encrypt entries in a zipfile" },
  { "zipdetails",	"Display the internal structure of zip files" },
  { "zipgrep",	"Search files in a ZIP archive for lines matching a pattern" },
  { "zipinfo",	"List detailed information about a ZIP archive" },
  { "zipnote",	"Write the comments in zipfile to stdout" },
  { "zipsplit",	"Split a zipfile into smaller zipfiles" },
  { "zjsdecode",	"Decode a ZjStream into human readable form" },
  { "zless",	"File perusal filter for crt viewing of compressed text" },
  { "zmore",	"File perusal filter for crt viewing of compressed text" },
  { "znew",	"Recompress .Z files to .gz files" },
  { "zstd",	"Compress or decompress .zst files" },
  { "zstdcat",	"Compress or decompress .zst files" },
  { "zstdgrep",	"Print lines matching a pattern in zstandard-compressed files" },
  { "zstdless",	"View zstandard-compressed files" },
  { "zstdmt",	"Compress or decompress .zst files" },
  { "{",	"Group commands" },
  { "}",	"End a command group" },
  { 0, 0 }
};

/* ------------------------------------------------------------------ */
/*		Global popularity, for ordering the popup	      */
/* ------------------------------------------------------------------ */

/* How commonly a command is used across Linux systems worldwide,
   independent of anything this particular user has personally typed
   (that is what the session ranking already covers, and takes
   priority over this).  Lower numbers sort first.  This is a coarse,
   hand-curated tier list, not a precise ranking - its only job is to
   put "ls" ahead of "lsb_release" and "less" ahead of "lslocks" when
   both match what was typed. */
typedef struct popularity_ent
{
  const char *cmd;
  int tier;			/* 0 = most common, higher = less so */
}
popularity_ent_t;

static const popularity_ent_t popularity[] =
{
  /* tier 0: used almost every session */
  { "ls", 0 }, { "cd", 0 }, { "pwd", 0 }, { "cat", 0 }, { "cp", 0 },
  { "mv", 0 }, { "rm", 0 }, { "mkdir", 0 }, { "grep", 0 }, { "find", 0 },
  { "echo", 0 }, { "man", 0 }, { "sudo", 0 }, { "chmod", 0 }, { "ssh", 0 },
  { "git", 0 }, { "vim", 0 }, { "nano", 0 }, { "ps", 0 }, { "kill", 0 },
  { "top", 0 }, { "history", 0 }, { "clear", 0 }, { "exit", 0 }, { "less", 0 },

  /* tier 1: very common */
  { "touch", 1 }, { "ln", 1 }, { "df", 1 }, { "du", 1 }, { "tar", 1 },
  { "curl", 1 }, { "wget", 1 }, { "ping", 1 }, { "ifconfig", 1 },
  { "ip", 1 }, { "whoami", 1 }, { "which", 1 }, { "diff", 1 },
  { "chown", 1 }, { "head", 1 }, { "tail", 1 }, { "sort", 1 },
  { "wc", 1 }, { "uniq", 1 }, { "xargs", 1 }, { "sed", 1 }, { "awk", 1 },
  { "scp", 1 }, { "rsync", 1 }, { "gzip", 1 }, { "unzip", 1 }, { "zip", 1 },
  { "htop", 1 }, { "id", 1 }, { "date", 1 }, { "uname", 1 }, { "free", 1 },
  { "su", 1 }, { "passwd", 1 }, { "mount", 1 }, { "reboot", 1 },
  { "shutdown", 1 }, { "systemctl", 1 }, { "docker", 1 }, { "python3", 1 },
  { "node", 1 }, { "make", 1 }, { "gcc", 1 }, { "apt", 1 }, { "pkg", 1 },

  /* tier 2: common, but reached for less often */
  { "ln -s", 2 }, { "jobs", 2 }, { "bg", 2 }, { "fg", 2 }, { "nice", 2 },
  { "env", 2 }, { "export", 2 }, { "printenv", 2 }, { "basename", 2 },
  { "dirname", 2 }, { "realpath", 2 }, { "stat", 2 }, { "file", 2 },
  { "locate", 2 }, { "tee", 2 }, { "xz", 2 }, { "seq", 2 }, { "sleep", 2 },
  { "time", 2 }, { "uptime", 2 }, { "who", 2 }, { "groups", 2 },
  { "lsof", 2 }, { "netstat", 2 }, { "ss", 2 }, { "dig", 2 },
  { "traceroute", 2 }, { "nc", 2 }, { "journalctl", 2 }, { "lsblk", 2 },
  { "gpg", 2 }, { "openssl", 2 }, { "md5sum", 2 }, { "vi", 2 },

  { 0, 0 }
};

#define SUGG_POPULARITY_UNKNOWN 9

/* Public: NAME's popularity tier, or SUGG_POPULARITY_UNKNOWN when it
   is not in the table - which sorts after every known command. */
int
sugg_cmd_popularity (const char *name)
{
  int i;

  if (name == 0)
    return SUGG_POPULARITY_UNKNOWN;
  for (i = 0; popularity[i].cmd; i++)
    if (strcmp (popularity[i].cmd, name) == 0)
      return popularity[i].tier;
  return SUGG_POPULARITY_UNKNOWN;
}

/* ------------------------------------------------------------------ */
/*	   Filtering internal/non-interactive helper binaries	      */
/* ------------------------------------------------------------------ */

/* Non-zero when NAME is a real installed executable that a person
   essentially never types by hand at an interactive prompt - a
   tracing tool's internal helper, an architecture-triplet-prefixed
   toolchain wrapper, or a version-suffixed compiler stub - rather
   than a genuine command.  This is a narrow, pattern-based filter on
   a small number of well-known SUFFIXES and PREFIXES; it does not
   judge how common a command is (that is what the popularity tier
   is for) and does not remove anything just for being obscure - a
   real, if rarely-used, tool like "latexmk" or "lastb" still shows.
   Only names matching one of these specific, recognizable shapes are
   hidden. */
int
sugg_cmd_is_noise (const char *name)
{
  size_t n;

  if (name == 0 || *name == '\0')
    return 0;
  n = strlen (name);

  /* BCC/eBPF tracing tools' compiled helpers: cachetop-bpfcc,
     execsnoop-bpfcc, ... - invoked by their unsuffixed wrapper name
     or a dedicated bcc-tools front end in normal use, not typed with
     this suffix. */
  if (n > 6 && strcmp (name + n - 6, "-bpfcc") == 0)
    return 1;

  /* Standalone bpftrace probe scripts registered as executables:
     capable.bt, oomkill.bt, ... */
  if (n > 3 && strcmp (name + n - 3, ".bt") == 0)
    return 1;

  /* Architecture-triplet-prefixed binutils/gcc wrappers: internal
     toolchain plumbing, invoked by build systems, not by hand -
     x86_64-linux-gnu-ar, aarch64-linux-gnu-strip, and similar. */
  if (strstr (name, "-linux-gnu-") != 0)
    return 1;

  /* Language-standard-suffixed compiler stubs: c89-gcc, c99-gcc,
     gnu99-gcc - "gcc -std=c99" is how these are actually reached. */
  if (n > 4 && strcmp (name + n - 4, "-gcc") == 0)
    {
      const char *p = name;

      while (*p && ((*p >= '0' && *p <= '9') ||
		    (*p >= 'a' && *p <= 'z')))
	p++;
      if (p != name && p == name + n - 4)
	return 1;
    }

  return 0;
}

/* ------------------------------------------------------------------ */
/*	  Tool-family fallback, for names whatis does not know      */
/* ------------------------------------------------------------------ */

/* Recognizable naming CONVENTIONS used across whole families of real
   Linux tools - not a guess at any one command's exact behaviour,
   just which family it belongs to.  Used only when neither the
   curated table nor a live whatis(1) lookup found anything, which on
   a typical desktop install mostly means the binary is present but
   its separate documentation package is not.  A generic, honestly
   scoped answer ("ext2/3/4 filesystem tool") beats a blank row for
   these; it is not invented specifics about what the command does. */
typedef struct family_ent
{
  const char *prefix;		/* 0: match by suffix instead */
  const char *suffix;
  const char *desc;
}
family_ent_t;

static const family_ent_t families[] =
{
  { "e2",		0,		"ext2/3/4 filesystem tool" },
  { "e4",		0,		"ext4 filesystem tool" },
  { "ebtables",	0,		"Ethernet bridge firewall" },
  { "iptables-",	0,		"Firewall rule tool" },
  { "nft",		0,		"Netfilter firewall tool" },
  { "avahi-",		0,		"Network service discovery" },
  { "gsettings-",	0,		"GNOME settings tool" },
  { "gnome-",		0,		"GNOME desktop tool" },
  { "gvfs-",		0,		"GNOME virtual filesystem" },
  { "networkd-",	0,		"Systemd networking tool" },
  { "resolvconf",	0,		"DNS resolver config" },
  { "certbot",		0,		"Manage SSL certificates" },
  { "letsencrypt",	0,		"Manage SSL certificates" },
  { "vboxmanage",	0,		"VirtualBox management tool" },
  { "wine",		0,		"Run Windows programs" },
  { "ldap",		0,		"LDAP directory tool" },
  { "pg_",		0,		"PostgreSQL tool" },
  { "mysql",		0,		"MySQL/MariaDB tool" },
  { "systemd-",		0,		"Systemd component" },
  { "nft",		0,		"Netfilter firewall tool" },
  { "iw",		0,		"Wireless networking tool" },
  { "btrfs",		0,		"Btrfs filesystem tool" },
  { "xfs_",		0,		"XFS filesystem tool" },
  { "zfs",		0,		"ZFS filesystem tool" },
  { "lvm",		0,		"LVM storage tool" },
  { "pv",		0,		"LVM storage tool" },
  { "vg",		0,		"LVM storage tool" },
  { "cryptsetup",	0,		"Disk encryption tool" },
  { "gpg",		0,		"Encryption/signing tool" },
  { "pkcs11",		0,		"PKCS#11 security tool" },
  { "python3-",		0,		"Python packaging tool" },
  { "pip",		0,		"Python package manager" },
  { "npm",		0,		"Node.js package manager" },
  { "perl",		0,		"Perl tool" },
  { "ruby",		0,		"Ruby tool" },
  { "docker-",		0,		"Docker tool" },
  { "kubectl",		0,		"Kubernetes tool" },
  { "brltty",		0,		"Braille display tool" },
  { "gp-",		0,		"GProfNG profiling tool" },
  { "gprofng",		0,		"GProfNG profiling tool" },
  { "steam.",		0,		"Steam utility" },
  { "pw-",		0,		"PipeWire tool" },
  { "json",		0,		"JSON tool" },
  { "pyserial-",	0,		"Serial port tool" },
  { "sha3",		0,		"SHA-3 checksum tool" },
  { "shake",		0,		"SHAKE checksum tool" },
  { "whoopsie",		0,		"Ubuntu error reporting" },
  { "pam_",		0,		"PAM authentication helper" },
  { "prompting-client",	0,		"Snap permission prompting" },
  { "cd-",		0,		"Color management tool" },
  { "gst",		0,		"GStreamer multimedia tool" },
  { "snap",		0,		"Snap package tool" },
  { "pybabel",		0,		"Python message catalog tool" },
  { "mesa-",		0,		"Mesa graphics tool" },
  { "sysprof-",		0,		"System profiler tool" },
  { "ps2",		0,		"PostScript conversion tool" },
  { 0,			"fsck",		"Filesystem check tool" },
  { 0,			"mkfs",		"Filesystem creation tool" },
  { 0,			"fdisk",	"Disk partitioning tool" },
  { 0,			"-bin",		"Compiled program" },
  { 0, 0, 0 }
};

static const char *
sugg_family_description (const char *name)
{
  int i;
  size_t nlen, plen, slen;

  if (name == 0 || *name == '\0')
    return 0;
  nlen = strlen (name);
  for (i = 0; families[i].desc; i++)
    {
      if (families[i].prefix)
	{
	  plen = strlen (families[i].prefix);
	  if (nlen >= plen && strncmp (name, families[i].prefix, plen) == 0)
	    return families[i].desc;
	}
      if (families[i].suffix)
	{
	  slen = strlen (families[i].suffix);
	  if (nlen >= slen &&
	      strcmp (name + nlen - slen, families[i].suffix) == 0)
	    return families[i].desc;
	}
    }
  return 0;
}

static const char *sugg_live_cmd_description (const char *cmd);

const char *
sugg_cmd_description (const char *cmd)
{
  int i;
  const char *fam;

  if (cmd == 0 || *cmd == '\0')
    return 0;
  for (i = 0; cmd_descs[i].cmd; i++)
    if (strcmp (cmd_descs[i].cmd, cmd) == 0)
      return cmd_descs[i].desc;

  /* No live whatis(1) subprocess is spawned from the popup any more.
     Several rounds of narrower fixes here (output sanitizing, a
     per-redraw budget, a longer timeout, then a global minimum gap
     between spawns) each addressed a real, specific way the popup
     could corrupt terminal output around those subprocess calls, but
     the corruption kept resurfacing in new forms.  Removing the
     subprocess call itself removes that entire class of risk, at
     the cost of coverage for commands outside the curated table and
     the tool-family patterns below - that trade is worth it. */
  fam = sugg_family_description (cmd);
  if (fam)
    return fam;
  return 0;
}

/* ------------------------------------------------------------------ */
/*		     Curated flags, with descriptions		      */
/* ------------------------------------------------------------------ */

/* One table serves both sugg_flag_description() and
   sugg_desc_flag_list(): flags and their descriptions are defined
   together, so a flag can never be offered by one function without a
   description available from the other. */
typedef struct flag_desc_ent
{
  const char *flag;
  const char *desc;
}
flag_desc_ent_t;

typedef struct cmd_flags_ent
{
  const char *cmd;
  const flag_desc_ent_t *flags;	/* NULL-flag-terminated */
}
cmd_flags_ent_t;

#define FLAG_TABLE(name, ...) \
  static const flag_desc_ent_t name[] = { __VA_ARGS__ { 0, 0 } }

FLAG_TABLE (flags_ls,
  { "-l",	"Long listing format" },
  { "-a",	"Show hidden files" },
  { "-la",	"Long listing, including hidden files" },
  { "-lah",	"Long listing, hidden files, human-readable sizes" },
  { "-lh",	"Long listing with human-readable sizes" },
  { "-R",	"List subdirectories recursively" },
  { "-t",	"Sort by modification time" },
  { "-S",	"Sort by file size" },
  { "-r",	"Reverse sort order" },
  { "-i",	"Show inode numbers" },
  { "--all",	"Show hidden files" },
  { "--help",	"Display help information" },
);

FLAG_TABLE (flags_cp,
  { "-r",	"Copy directories recursively" },
  { "-i",	"Prompt before overwriting" },
  { "-v",	"Show files as they are copied" },
  { "-a",	"Preserve permissions, links and timestamps" },
  { "-u",	"Copy only when the source is newer" },
);

FLAG_TABLE (flags_mv,
  { "-i",	"Prompt before overwriting" },
  { "-v",	"Show files as they are moved" },
  { "-n",	"Never overwrite an existing file" },
);

FLAG_TABLE (flags_rm,
  { "-r",	"Remove directories recursively" },
  { "-f",	"Remove without prompting" },
  { "-rf",	"Remove directories recursively, without prompting" },
  { "-i",	"Prompt before every removal" },
  { "-v",	"Show files as they are removed" },
);

FLAG_TABLE (flags_mkdir,
  { "-p",	"Create parent directories as needed" },
  { "-v",	"Show directories as they are created" },
);

FLAG_TABLE (flags_cat,
  { "-n",	"Number all output lines" },
  { "-b",	"Number non-blank output lines" },
  { "-A",	"Show all non-printing characters" },
);

FLAG_TABLE (flags_chmod,
  { "+x",	"Make the file executable" },
  { "755",	"rwx for owner, rx for group and others" },
  { "644",	"rw for owner, r for group and others" },
  { "-R",	"Change permissions recursively" },
  { "u+x",	"Add execute permission for the owner" },
  { "a+r",	"Add read permission for everyone" },
);

FLAG_TABLE (flags_chown,
  { "-R",	"Change ownership recursively" },
);

FLAG_TABLE (flags_find,
  { ".",		"Search starting in the current directory" },
  { "-name",		"Match files by name" },
  { "-type f",		"Match regular files only" },
  { "-type d",		"Match directories only" },
  { "-size",		"Match files by size" },
  { "-mtime",		"Match files by modification time" },
);

FLAG_TABLE (flags_grep,
  { "-i",	"Ignore case" },
  { "-r",	"Search directories recursively" },
  { "-n",	"Show line numbers" },
  { "-v",	"Invert the match" },
  { "-l",	"Show only matching file names" },
  { "-c",	"Count matching lines" },
  { "-E",	"Use extended regular expressions" },
  { "-w",	"Match whole words only" },
);

FLAG_TABLE (flags_ps,
  { "aux",	"Show all processes for all users" },
  { "-e",	"Show every process" },
  { "-ef",	"Show every process, full format" },
);

FLAG_TABLE (flags_kill,
  { "-9",	"Force-kill a process" },
  { "-15",	"Terminate a process gracefully" },
  { "-l",	"List signal names" },
);

FLAG_TABLE (flags_df,
  { "-h",	"Show sizes in human-readable form" },
  { "-T",	"Show the filesystem type" },
);

FLAG_TABLE (flags_du,
  { "-h",	"Show sizes in human-readable form" },
  { "-sh",	"Show a human-readable total for a directory" },
  { "-s",	"Show only a total, not per file" },
);

FLAG_TABLE (flags_tar,
  { "-cvf",	"Create an archive, listing files, to FILE" },
  { "-xvf",	"Extract an archive, listing files, from FILE" },
  { "-czvf",	"Create a gzip-compressed archive, listing files" },
  { "-xzvf",	"Extract a gzip-compressed archive, listing files" },
  { "-tvf",	"List an archive's contents" },
);

FLAG_TABLE (flags_zip,
  { "-r",	"Add a directory recursively" },
);

FLAG_TABLE (flags_unzip,
  { "-l",	"List an archive's contents" },
  { "-d",	"Extract to a given directory" },
);

FLAG_TABLE (flags_wget,
  { "-c",	"Resume a partial download" },
  { "-O",	"Write output to a given file" },
  { "-q",	"Suppress progress output" },
);

FLAG_TABLE (flags_curl,
  { "-O",	"Save output to a file named like the URL" },
  { "-I",	"Fetch headers only" },
  { "-L",	"Follow redirects" },
  { "-s",	"Silent mode" },
  { "-o",	"Write output to a given file" },
);

FLAG_TABLE (flags_git,
  { "status",		"Show the working tree status" },
  { "add .",		"Stage all changes" },
  { "commit -m",	"Record changes with a message" },
  { "push",		"Upload commits to a remote" },
  { "pull",		"Fetch and merge from a remote" },
  { "log",		"Show commit history" },
  { "branch",		"List, create or delete branches" },
  { "checkout",		"Switch branches or restore files" },
  { "switch",		"Switch branches" },
  { "clone",		"Clone a repository" },
  { "diff",		"Show changes between commits" },
  { "stash",		"Shelve changes temporarily" },
);

FLAG_TABLE (flags_head,
  { "-n",	"Show the first N lines" },
  { "-c",	"Show the first N bytes" },
);

FLAG_TABLE (flags_tail,
  { "-n",	"Show the last N lines" },
  { "-f",	"Follow the file as it grows" },
  { "-c",	"Show the last N bytes" },
);

FLAG_TABLE (flags_sort,
  { "-n",	"Sort numerically" },
  { "-r",	"Sort in reverse order" },
  { "-u",	"Sort and remove duplicates" },
  { "-k",	"Sort by a specific field" },
);

FLAG_TABLE (flags_ln,
  { "-s",	"Create a symbolic link" },
  { "-sf",	"Create a symbolic link, replacing an existing one" },
);

FLAG_TABLE (flags_ip,
  { "a",	"Show IP addresses" },
  { "addr",	"Show IP addresses" },
  { "link",	"Show network interfaces" },
  { "route",	"Show the routing table" },
);

FLAG_TABLE (flags_systemctl,
  { "status",	"Show a service's current status" },
  { "start",	"Start a service" },
  { "stop",	"Stop a service" },
  { "restart",	"Restart a service" },
  { "enable",	"Start a service at boot" },
  { "disable",	"Stop a service starting at boot" },
);

FLAG_TABLE (flags_apt,
  { "update",	"Refresh the package list" },
  { "upgrade",	"Upgrade installed packages" },
  { "install",	"Install a package" },
  { "remove",	"Remove a package" },
  { "search",	"Search for a package" },
  { "list",	"List packages" },
);

/* Exact wording requested for man's most-used options. */
FLAG_TABLE (flags_man,
  { "-h",	"Display help information" },
  { "--help",	"Display help information" },
  { "-k",	"Search manual page names and descriptions" },
  { "--apropos", "Search manual page names and descriptions" },
  { "-f",	"Display one-line manual page descriptions" },
  { "--whatis",	"Display one-line manual page descriptions" },
  { "-a",	"Display all matching manual pages" },
  { "--all",	"Display all matching manual pages" },
  { "-w",	"Display the location of manual page files" },
  { "--path",	"Display the location of manual page files" },
  { "-C",	"Use this user configuration file" },
);

static const cmd_flags_ent_t cmd_flags[] =
{
  { "apt",	flags_apt },
  { "cat",	flags_cat },
  { "chmod",	flags_chmod },
  { "chown",	flags_chown },
  { "cp",	flags_cp },
  { "curl",	flags_curl },
  { "df",	flags_df },
  { "du",	flags_du },
  { "find",	flags_find },
  { "git",	flags_git },
  { "grep",	flags_grep },
  { "head",	flags_head },
  { "ip",	flags_ip },
  { "kill",	flags_kill },
  { "ln",	flags_ln },
  { "ls",	flags_ls },
  { "man",	flags_man },
  { "mkdir",	flags_mkdir },
  { "mv",	flags_mv },
  { "ps",	flags_ps },
  { "rm",	flags_rm },
  { "sort",	flags_sort },
  { "systemctl", flags_systemctl },
  { "tail",	flags_tail },
  { "tar",	flags_tar },
  { "unzip",	flags_unzip },
  { "wget",	flags_wget },
  { "zip",	flags_zip },
  { 0, 0 }
};

static const flag_desc_ent_t *
find_cmd_flags (const char *cmd)
{
  int i;

  if (cmd == 0)
    return 0;
  for (i = 0; cmd_flags[i].cmd; i++)
    if (strcmp (cmd_flags[i].cmd, cmd) == 0)
      return cmd_flags[i].flags;
  return 0;
}

const char *
sugg_flag_description (const char *cmd, const char *flag)
{
  const flag_desc_ent_t *flags;
  int i;

  flags = find_cmd_flags (cmd);
  if (flags == 0 || flag == 0)
    return 0;
  for (i = 0; flags[i].flag; i++)
    if (strcmp (flags[i].flag, flag) == 0)
      return flags[i].desc;
  return 0;
}

const char * const *
sugg_desc_flag_list (const char *cmd)
{
  static const char *buf[SUGG_DESC_FLAGLIST_MAX + 1];
  const flag_desc_ent_t *flags;
  int i;

  flags = find_cmd_flags (cmd);
  if (flags == 0)
    return 0;
  for (i = 0; flags[i].flag && i < SUGG_DESC_FLAGLIST_MAX; i++)
    buf[i] = flags[i].flag;
  buf[i] = 0;
  return buf;
}

/* Real, accurate descriptions for the small set of flags close enough
   to universal across command-line tools to describe without knowing
   the specific command; offered only when the typed command has no
   curated entry of its own. */
static const char * const universal_flags[] =
{
  "--help", "--version", "-h", "-v", "-r", "-f", "-i", "-a", "-l",
  "-n", "-q", "-s", "-o", "-c", 0
};

const char * const *
sugg_universal_flags (void)
{
  return universal_flags;
}

/* A real, accurate description for a universal flag, independent of
   any specific command - safe because these have the same meaning
   almost everywhere they appear. */
const char *
sugg_universal_flag_description (const char *flag)
{
  static const flag_desc_ent_t d[] =
    {
      { "--help",    "Display help information" },
      { "--version", "Display version information" },
      { "-h",	     "Display help information" },
      { "-v",	     "Show more detail while running (verbose)" },
      { "-r",	     "Apply the action recursively" },
      { "-f",	     "Force the action, skipping prompts" },
      { "-i",	     "Prompt for confirmation before acting" },
      { "-a",	     "Include everything, including hidden entries" },
      { "-l",	     "Use a long, detailed output format" },
      { "-n",	     "Show what would happen without doing it" },
      { "-q",	     "Suppress normal output (quiet)" },
      { "-s",	     "Suppress normal output (silent)" },
      { "-o",	     "Write output to a given file" },
      { "-c",	     "Read commands from a string" },
      { 0, 0 }
    };
  int i;

  if (flag == 0)
    return 0;
  for (i = 0; d[i].flag; i++)
    if (strcmp (d[i].flag, flag) == 0)
      return d[i].desc;
  return 0;
}

/* ------------------------------------------------------------------ */
/*	  Live lookup against the system's whatis(1) database	      */
/* ------------------------------------------------------------------ */

/* At most this many NEW (uncached) whatis(1) lookups are allowed
   per redraw.  A single popup can show several items with no curated
   description at once; spawning a real subprocess with its own
   fork/exec/pipe/timeout for every one of them in the same keystroke
   was found to risk overlapping, slow terminal writes on some
   systems.  Anything past the budget is simply left blank for this
   redraw - it resolves, and is cached, within the next keystroke or
   two, at essentially zero cost from then on. */
#define SUGG_LIVE_LOOKUP_BUDGET 2	/* deliberately conservative: v3.0
					   made this reset on every scroll step as
					   well as every keystroke, and rapid
					   scrolling piling up several redraws in a
					   row - each spawning up to this many
					   subprocesses - was found to still risk
					   overlapping terminal writes.  Coverage
					   still completes; it just takes a couple
					   more scroll steps to do it. */

static int live_lookup_budget = SUGG_LIVE_LOOKUP_BUDGET;

/* Called once at the start of every redraw, before any command
   description is requested. */
void
sugg_live_lookup_reset (void)
{
  live_lookup_budget = SUGG_LIVE_LOOKUP_BUDGET;
}

/* Session-only cache: computed at most once per command name, never
   written to disk, gone when the shell exits - the same rule already
   used for the popup's ranking data.  A NULL desc means "looked up,
   nothing found", which is cached too, so a name whatis does not know
   is never retried. */
typedef struct live_cache_ent
{
  char *cmd;
  char *desc;			/* NULL: confirmed no description exists */
  int resolved;			/* 0: not looked up yet */
}
live_cache_ent_t;

#define LIVE_CACHE_SLOTS 128

static char *sanitize_and_truncate (const char *raw);

static live_cache_ent_t live_cache[LIVE_CACHE_SLOTS];
static int live_cache_count = 0;

static live_cache_ent_t *
live_cache_find (const char *cmd)
{
  int i;

  for (i = 0; i < live_cache_count; i++)
    if (strcmp (live_cache[i].cmd, cmd) == 0)
      return &live_cache[i];
  return 0;
}

/* No-op SIGALRM handler: its only purpose is to interrupt the read(2)
   below with EINTR when the timer fires; nothing needs to run in it. */
static void
alrm_noop (int sig)
{
}

/* Run "whatis <cmd>" via execlp - no shell involved, so nothing in
   CMD is ever interpreted as shell syntax - bounded by a 200ms hard
   timer so a slow or hung whatis can never stall a keystroke.  Parses
   the standard man-db output "name (section) - description",
   including the multi-alias form "name, name2 (section) - desc".
   Returns a malloc'd description, or NULL. */
/* A minimum real-world gap enforced between the START of one
   whatis(1) spawn and the next, regardless of which redraw or
   keystroke triggered it.  The per-draw budget alone was not
   enough: several redraws in quick succession (fast scrolling)
   could still each spend their own budget back-to-back with no
   gap at all between the underlying subprocess starts.  This is
   the actual throttle against that. */
#define SUGG_SPAWN_MIN_GAP_MS 60

static struct timeval last_spawn_at;
static int have_last_spawn = 0;

static int
spawn_gap_ok (void)
{
  struct timeval now;
  long ms;

  gettimeofday (&now, 0);
  if (have_last_spawn == 0)
    {
      last_spawn_at = now;
      have_last_spawn = 1;
      return 1;
    }
  ms = (now.tv_sec - last_spawn_at.tv_sec) * 1000 +
       (now.tv_usec - last_spawn_at.tv_usec) / 1000;
  if (ms < SUGG_SPAWN_MIN_GAP_MS)
    return 0;
  last_spawn_at = now;
  return 1;
}

static char *
run_whatis (const char *cmd)
{
  int pfd[2];
  pid_t pid;
  char buf[512];
  ssize_t n;
  char *nl, *dash;
  struct sigaction sa, old_sa;
  struct itimerval it, old_it;

  if (pipe (pfd) != 0)
    return 0;

  pid = fork ();
  if (pid < 0)
    {
      close (pfd[0]);
      close (pfd[1]);
      return 0;
    }

  if (pid == 0)
    {
      int devnull;

      close (pfd[0]);
      dup2 (pfd[1], 1);
      close (pfd[1]);
      devnull = open ("/dev/null", O_WRONLY);
      if (devnull >= 0)
	dup2 (devnull, 2);
      execlp ("whatis", "whatis", cmd, (char *)0);
      _exit (127);		/* whatis not installed: parent sees EOF */
    }

  close (pfd[1]);

  memset (&sa, 0, sizeof (sa));
  sa.sa_handler = alrm_noop;
  sigemptyset (&sa.sa_mask);
  sigaction (SIGALRM, &sa, &old_sa);
  memset (&it, 0, sizeof (it));
  it.it_value.tv_sec = 0;
  it.it_value.tv_usec = 300000;	/* 300ms: a real man-db database can
					   take longer to search than a
					   synthetic/empty one; 80ms was
					   found to silently time out real
					   lookups that succeed instantly
					   when run by hand with no limit */
  setitimer (ITIMER_REAL, &it, &old_it);

  n = read (pfd[0], buf, sizeof (buf) - 1);

  memset (&it, 0, sizeof (it));
  setitimer (ITIMER_REAL, &it, 0);
  sigaction (SIGALRM, &old_sa, 0);
  close (pfd[0]);

  if (n <= 0)
    {
      kill (pid, SIGKILL);
      waitpid (pid, 0, 0);
      return 0;
    }
  waitpid (pid, 0, 0);

  buf[n] = '\0';
  nl = strchr (buf, '\n');
  if (nl)
    *nl = '\0';
  dash = strstr (buf, " - ");
  if (dash == 0)
    return 0;			/* "nothing appropriate", or no match */
  return sanitize_and_truncate (dash + 3);
}

/* Maximum length of any description this module hands out, in
   display columns.  whatis(1) descriptions in particular can run to
   a full sentence; without a hard cap here a long one would either
   overflow the popup box or force it to steal columns from the
   command name to compensate.  Descriptions are capped to at most
   three words, matching the short, glanceable style used throughout
   the popup ("List files", "Change directory") rather than a cut-off
   sentence; any byte outside printable ASCII - a small number of man
   pages embed one, and whatis output is otherwise untrusted external
   process output - is dropped first, and a hard character limit
   backstops the rare case of a few very long words. */
#define SUGG_DESC_MAX_WORDS 3
#define SUGG_DESC_MAX_LEN   26		/* backstop for very long words */

static char *
sanitize_and_truncate (const char *raw)
{
  char clean[512];
  size_t ci, ri;
  char *out;
  int word, i;
  size_t cut, len;

  ci = 0;
  for (ri = 0; raw[ri] && ci + 1 < sizeof (clean); ri++)
    {
      unsigned char c = (unsigned char)raw[ri];

      if (c >= 0x20 && c < 0x7f)
	clean[ci++] = (char)c;
      else if (c == '\t')
	clean[ci++] = ' ';
      /* other control/high bytes: dropped, not substituted, so the
	 phrase still reads naturally */
    }
  while (ci > 0 && clean[ci - 1] == ' ')
    ci--;				/* trailing blanks from a dropped byte */
  clean[ci] = '\0';
  if (ci == 0)
    return 0;

  /* Walk to the end of the SUGG_DESC_MAX_WORDS'th word: everything
     after that is dropped outright, not ellipsised - three real
     words is the target length, not a truncation of something
     longer. */
  cut = 0;
  word = 0;
  i = 0;
  while (clean[i] && word < SUGG_DESC_MAX_WORDS)
    {
      while (clean[i] == ' ')
	i++;
      if (clean[i] == '\0')
	break;
      while (clean[i] && clean[i] != ' ')
	i++;
      word++;
      cut = (size_t)i;
    }
  if (cut == 0 || cut > ci)
    cut = ci;
  clean[cut] = '\0';
  len = cut;

  if (len <= SUGG_DESC_MAX_LEN)
    return savestring (clean);

  /* One pathologically long word (rare): hard-cut it, no ellipsis -
     the box must stay rectangular no matter what whatis returns. */
  out = (char *)xmalloc (SUGG_DESC_MAX_LEN + 1);
  memcpy (out, clean, SUGG_DESC_MAX_LEN);
  out[SUGG_DESC_MAX_LEN] = '\0';
  return out;
}

/* Fallback used by sugg_cmd_description() when CMD is not in the
   curated table above: one cached whatis(1) lookup per command name
   per session. */
static const char *
sugg_live_cmd_description (const char *cmd)
{
  live_cache_ent_t *e;
  char *d;
  const char *fam;

  if (cmd == 0 || *cmd == '\0')
    return 0;

  e = live_cache_find (cmd);
  if (e && e->resolved)
    return e->desc;		/* already looked up this session */

  if (live_lookup_budget <= 0 || spawn_gap_ok () == 0)
    {
      /* No subprocess budget left in this redraw, or the last real
	 spawn was too recent (fast scrolling piling up several
	 redraws in a row).  A tool-family pattern match costs
	 nothing and can still answer; if none matches, leave this
	 command UNRESOLVED (not cached) so a real whatis(1) attempt
	 still happens on a later redraw, rather than permanently
	 giving up on it. */
      return sugg_family_description (cmd);
    }
  live_lookup_budget--;

  d = run_whatis (cmd);
  if (d == 0)
    {
      /* whatis genuinely has nothing - common on a desktop install
	 where a tool's binary is present but its separate
	 documentation package is not.  A recognizable family name
	 (e2fsck, ldapadd, ...) still gets an honestly-scoped answer
	 instead of staying blank. */
      fam = sugg_family_description (cmd);
      if (fam)
	d = savestring ((char *)fam);
    }

  if (e == 0 && live_cache_count < LIVE_CACHE_SLOTS)
    {
      e = &live_cache[live_cache_count++];
      e->cmd = savestring (cmd);
    }
  if (e)
    {
      e->desc = d;
      e->resolved = 1;
    }
  else
    xfree (d);			/* cache full: still answer, just don't keep it */

  return d;
}
