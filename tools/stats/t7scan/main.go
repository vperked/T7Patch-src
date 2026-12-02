// t7scan: searches the whole address space of the running game for byte
// needles, and can dump any region it finds.
//
//	t7scan.exe find <needle> [<needle>...]
//	t7scan.exe dump <hex-address> <hex-size> <outfile>
//
// Used to locate the loaded DDL asset (its member-name table is not inside the
// module image, so the section dump does not contain it).
package main

import (
	"encoding/hex"
	"fmt"
	"os"
	"strconv"
	"strings"
	"syscall"
	"unsafe"
)

const (
	processVMRead           = 0x0010
	processQueryInformation = 0x0400
	memCommit               = 0x1000
	pageGuard               = 0x100
	pageNoAccess            = 0x01
	targetImage             = "BlackOps3.exe"
)

var (
	kernel32              = syscall.NewLazyDLL("kernel32.dll")
	procReadProcessMemory = kernel32.NewProc("ReadProcessMemory")
	procVirtualQueryEx    = kernel32.NewProc("VirtualQueryEx")
)

type memoryBasicInformation struct {
	BaseAddress       uintptr
	AllocationBase    uintptr
	AllocationProtect uint32
	pad1              uint32
	RegionSize        uintptr
	State             uint32
	Protect           uint32
	Type              uint32
	pad2              uint32
}

func findPid() (uint32, error) {
	snap, err := syscall.CreateToolhelp32Snapshot(syscall.TH32CS_SNAPPROCESS, 0)
	if err != nil {
		return 0, err
	}
	defer syscall.CloseHandle(snap)
	var pe syscall.ProcessEntry32
	pe.Size = uint32(unsafe.Sizeof(pe))
	for err = syscall.Process32First(snap, &pe); err == nil; err = syscall.Process32Next(snap, &pe) {
		if syscall.UTF16ToString(pe.ExeFile[:]) == targetImage {
			return pe.ProcessID, nil
		}
	}
	return 0, fmt.Errorf("%s is not running", targetImage)
}

func open() (syscall.Handle, error) {
	pid, err := findPid()
	if err != nil {
		return 0, err
	}
	fmt.Fprintf(os.Stderr, "%s pid %d\n", targetImage, pid)
	return syscall.OpenProcess(processVMRead|processQueryInformation, false, pid)
}

func readAt(h syscall.Handle, addr uintptr, buf []byte) int {
	var read uintptr
	procReadProcessMemory.Call(uintptr(h), addr,
		uintptr(unsafe.Pointer(&buf[0])), uintptr(len(buf)), uintptr(unsafe.Pointer(&read)))
	return int(read)
}

func query(h syscall.Handle, addr uintptr) (memoryBasicInformation, bool) {
	var mbi memoryBasicInformation
	r, _, _ := procVirtualQueryEx.Call(uintptr(h), addr,
		uintptr(unsafe.Pointer(&mbi)), unsafe.Sizeof(mbi))
	return mbi, r != 0
}

func readable(mbi memoryBasicInformation) bool {
	if mbi.State != memCommit {
		return false
	}
	if mbi.Protect&pageGuard != 0 || mbi.Protect&pageNoAccess != 0 {
		return false
	}
	return true
}

func find(h syscall.Handle, needles [][]byte) {
	var addr uintptr
	const window = 64
	for {
		mbi, ok := query(h, addr)
		if !ok || mbi.RegionSize == 0 {
			break
		}
		next := mbi.BaseAddress + mbi.RegionSize
		if next <= addr {
			break
		}
		if readable(mbi) {
			size := int(mbi.RegionSize)
			if size > 0 {
				buf := make([]byte, size)
				n := readAt(h, mbi.BaseAddress, buf)
				buf = buf[:n]
				for _, needle := range needles {
					for off := 0; ; {
						i := indexFrom(buf, needle, off)
						if i < 0 {
							break
						}
						hit := mbi.BaseAddress + uintptr(i)
						lo := i - window
						if lo < 0 {
							lo = 0
						}
						hi := i + len(needle) + window
						if hi > len(buf) {
							hi = len(buf)
						}
						fmt.Printf("%#x  region=%#x size=%#x type=%#x prot=%#x  %q\n",
							hit, mbi.BaseAddress, mbi.RegionSize, mbi.Type, mbi.Protect,
							printable(buf[lo:hi]))
						off = i + len(needle)
					}
				}
			}
		}
		addr = next
	}
}

func indexFrom(hay, needle []byte, from int) int {
	if from >= len(hay) {
		return -1
	}
	i := bytesIndex(hay[from:], needle)
	if i < 0 {
		return -1
	}
	return from + i
}

func bytesIndex(h, n []byte) int {
	if len(n) == 0 || len(h) < len(n) {
		return -1
	}
	first := n[0]
	for i := 0; i+len(n) <= len(h); i++ {
		if h[i] != first {
			continue
		}
		match := true
		for j := 1; j < len(n); j++ {
			if h[i+j] != n[j] {
				match = false
				break
			}
		}
		if match {
			return i
		}
	}
	return -1
}

func printable(b []byte) string {
	var sb strings.Builder
	for _, c := range b {
		if c >= 0x20 && c < 0x7f {
			sb.WriteByte(c)
		} else {
			sb.WriteByte('.')
		}
	}
	return sb.String()
}

func dumpRegion(h syscall.Handle, addr uintptr, size int, out string) error {
	buf := make([]byte, size)
	n := readAt(h, addr, buf)
	if n == 0 {
		return fmt.Errorf("read %#x failed", addr)
	}
	if err := os.WriteFile(out, buf[:n], 0o644); err != nil {
		return err
	}
	fmt.Printf("wrote %s (%#x bytes from %#x)\n", out, n, addr)
	return nil
}

func main() {
	if len(os.Args) < 3 {
		fmt.Println("usage: t7scan find <needle>... | t7scan dump <addr> <size> <outfile>")
		os.Exit(2)
	}
	h, err := open()
	if err != nil {
		fmt.Println("error:", err)
		os.Exit(1)
	}
	defer syscall.CloseHandle(h)

	switch os.Args[1] {
	case "find":
		var needles [][]byte
		for _, a := range os.Args[2:] {
			if strings.HasPrefix(a, "hex:") {
				b, err := hex.DecodeString(a[4:])
				if err != nil {
					fmt.Println("bad hex needle:", a)
					os.Exit(2)
				}
				needles = append(needles, b)
				continue
			}
			needles = append(needles, []byte(a))
		}
		find(h, needles)
	case "dump":
		if len(os.Args) < 5 {
			fmt.Println("usage: t7scan dump <addr> <size> <outfile>")
			os.Exit(2)
		}
		addr, err1 := strconv.ParseUint(strings.TrimPrefix(os.Args[2], "0x"), 16, 64)
		size, err2 := strconv.ParseUint(strings.TrimPrefix(os.Args[3], "0x"), 16, 64)
		if err1 != nil || err2 != nil {
			fmt.Println("addr and size must be hex")
			os.Exit(2)
		}
		if err := dumpRegion(h, uintptr(addr), int(size), os.Args[4]); err != nil {
			fmt.Println("error:", err)
			os.Exit(1)
		}
	default:
		fmt.Println("unknown command", os.Args[1])
		os.Exit(2)
	}
}
