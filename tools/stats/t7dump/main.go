// t7dump: dumps the decrypted BlackOps3.exe image out of the running game.
//
// The on-disk executable is Arxan-packed (.text/.rdata entropy ~7.9; not even
// dvar name strings are present in the file), so the DDL member names and the
// stat key tables only exist after the game unpacks itself in memory. This
// reads the mapped module back out section by section, skipping pages that are
// not committed, and writes one file per section named after its RVA.
//
// Build: go build -o t7dump.exe .
// Run:   t7dump.exe <outdir>      (with Black Ops III running)
package main

import (
	"encoding/binary"
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"syscall"
	"unsafe"
)

const (
	processVMRead           = 0x0010
	processQueryInformation = 0x0400
	th32csSnapModule        = 0x00000008
	th32csSnapModule32      = 0x00000010
	memCommit               = 0x1000
	targetImage             = "BlackOps3.exe"
	// .data has a ~390 MB virtual size; cap per-section dumps so the output
	// stays manageable. Strings and code live well inside this.
	maxSectionDump int64 = 96 << 20
)

var (
	kernel32              = syscall.NewLazyDLL("kernel32.dll")
	procReadProcessMemory = kernel32.NewProc("ReadProcessMemory")
	procVirtualQueryEx    = kernel32.NewProc("VirtualQueryEx")
	procModule32FirstW    = kernel32.NewProc("Module32FirstW")
)

// MODULEENTRY32W; the Go standard library does not declare it.
type moduleEntry32W struct {
	Size         uint32
	ModuleID     uint32
	ProcessID    uint32
	GlblcntUsage uint32
	ProccntUsage uint32
	ModBaseAddr  uintptr
	ModBaseSize  uint32
	Module       syscall.Handle
	Name         [256]uint16
	ExePath      [260]uint16
}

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

type section struct {
	Name string `json:"name"`
	RVA  uint32 `json:"rva"`
	Size uint32 `json:"virtual_size"`
	File string `json:"file"`
	Got  int64  `json:"bytes_read"`
}

type manifest struct {
	Pid      uint32    `json:"pid"`
	Base     uint64    `json:"module_base"`
	Size     uint32    `json:"module_size"`
	Sections []section `json:"sections"`
}

// findGame locates the running game and its main module.
func findGame() (pid uint32, base uintptr, size uint32, err error) {
	procSnap, err := syscall.CreateToolhelp32Snapshot(syscall.TH32CS_SNAPPROCESS, 0)
	if err != nil {
		return 0, 0, 0, err
	}
	defer syscall.CloseHandle(procSnap)

	var pe syscall.ProcessEntry32
	pe.Size = uint32(unsafe.Sizeof(pe))
	for err = syscall.Process32First(procSnap, &pe); err == nil; err = syscall.Process32Next(procSnap, &pe) {
		if syscall.UTF16ToString(pe.ExeFile[:]) != targetImage {
			continue
		}
		modSnap, merr := syscall.CreateToolhelp32Snapshot(th32csSnapModule|th32csSnapModule32, pe.ProcessID)
		if merr != nil {
			continue
		}
		var me moduleEntry32W
		me.Size = uint32(unsafe.Sizeof(me))
		r, _, callErr := procModule32FirstW.Call(uintptr(modSnap), uintptr(unsafe.Pointer(&me)))
		syscall.CloseHandle(modSnap)
		if r == 0 {
			err = callErr
			continue
		}
		return pe.ProcessID, me.ModBaseAddr, me.ModBaseSize, nil
	}
	return 0, 0, 0, fmt.Errorf("%s is not running", targetImage)
}

func readMemory(h syscall.Handle, addr uintptr, buf []byte) (int, error) {
	var read uintptr
	r, _, e := procReadProcessMemory.Call(uintptr(h), addr,
		uintptr(unsafe.Pointer(&buf[0])), uintptr(len(buf)), uintptr(unsafe.Pointer(&read)))
	if r == 0 && read == 0 {
		return 0, e
	}
	return int(read), nil
}

func committed(h syscall.Handle, addr uintptr) (uintptr, bool) {
	var mbi memoryBasicInformation
	r, _, _ := procVirtualQueryEx.Call(uintptr(h), addr,
		uintptr(unsafe.Pointer(&mbi)), unsafe.Sizeof(mbi))
	if r == 0 {
		return 0, false
	}
	return mbi.RegionSize, mbi.State == memCommit
}

func trimAtNUL(b []byte) []byte {
	for i, c := range b {
		if c == 0 {
			return b[:i]
		}
	}
	return b
}

// sectionsFromHeaders reads the PE headers back out of the live process: the
// mapped headers are not encrypted and give the real section layout.
func sectionsFromHeaders(h syscall.Handle, base uintptr) ([]section, error) {
	hdr := make([]byte, 0x1000)
	if _, err := readMemory(h, base, hdr); err != nil {
		return nil, fmt.Errorf("read PE headers: %w", err)
	}
	if hdr[0] != 0x4D || hdr[1] != 0x5A { // MZ
		return nil, fmt.Errorf("no MZ signature at module base")
	}
	peOff := binary.LittleEndian.Uint32(hdr[0x3C:])
	if int(peOff)+0x18 > len(hdr) {
		return nil, fmt.Errorf("PE header offset out of range")
	}
	numSections := binary.LittleEndian.Uint16(hdr[peOff+6:])
	optSize := binary.LittleEndian.Uint16(hdr[peOff+20:])
	table := int(peOff) + 24 + int(optSize)

	var out []section
	for i := 0; i < int(numSections); i++ {
		o := table + i*40
		if o+40 > len(hdr) {
			break
		}
		out = append(out, section{
			Name: string(trimAtNUL(hdr[o : o+8])),
			Size: binary.LittleEndian.Uint32(hdr[o+8:]),
			RVA:  binary.LittleEndian.Uint32(hdr[o+12:]),
		})
	}
	return out, nil
}

func safeName(name string, rva uint32) string {
	clean := make([]byte, 0, len(name))
	for i := 0; i < len(name); i++ {
		c := name[i]
		switch {
		case c == 0x2E || c == 0x5F: // . _
			clean = append(clean, c)
		case c >= 0x30 && c <= 0x39, c >= 0x41 && c <= 0x5A, c >= 0x61 && c <= 0x7A:
			clean = append(clean, c)
		}
	}
	return fmt.Sprintf("%08x%s.bin", rva, string(clean))
}

// dumpSection writes one section to disk. Offsets inside the file are relative
// to the section RVA, with uncommitted pages written as zeros so the file can
// be loaded flat at <base + RVA>.
func dumpSection(h syscall.Handle, base uintptr, s *section, outDir string) error {
	size := int64(s.Size)
	if size > maxSectionDump {
		size = maxSectionDump
	}
	s.File = safeName(s.Name, s.RVA)
	f, err := os.Create(filepath.Join(outDir, s.File))
	if err != nil {
		return err
	}
	defer f.Close()

	const chunk = 1 << 20
	buf := make([]byte, chunk)
	zero := make([]byte, chunk)

	for off := int64(0); off < size; {
		addr := base + uintptr(s.RVA) + uintptr(off)
		todo := size - off
		if todo > chunk {
			todo = chunk
		}

		regionSize, isCommitted := committed(h, addr)
		if !isCommitted {
			skip := int64(regionSize)
			if skip <= 0 || skip > todo {
				skip = todo
			}
			if _, err := f.Write(zero[:skip]); err != nil {
				return err
			}
			off += skip
			continue
		}

		n, err := readMemory(h, addr, buf[:todo])
		if err != nil && n == 0 {
			if _, err := f.Write(zero[:todo]); err != nil {
				return err
			}
			off += todo
			continue
		}
		if _, err := f.Write(buf[:n]); err != nil {
			return err
		}
		if int64(n) < todo {
			if _, err := f.Write(zero[:todo-int64(n)]); err != nil {
				return err
			}
		}
		s.Got += int64(n)
		off += todo
	}
	return nil
}

func main() {
	outDir := "dump"
	if len(os.Args) > 1 {
		outDir = os.Args[1]
	}
	if err := os.MkdirAll(outDir, 0o755); err != nil {
		fmt.Println("error:", err)
		os.Exit(1)
	}

	pid, base, size, err := findGame()
	if err != nil {
		fmt.Println("error:", err)
		os.Exit(1)
	}
	fmt.Printf("%s pid %d, module base %#x, mapped size %#x\n", targetImage, pid, base, size)

	h, err := syscall.OpenProcess(processVMRead|processQueryInformation, false, pid)
	if err != nil {
		fmt.Println("OpenProcess failed:", err)
		os.Exit(1)
	}
	defer syscall.CloseHandle(h)

	sections, err := sectionsFromHeaders(h, base)
	if err != nil {
		fmt.Println("error:", err)
		os.Exit(1)
	}

	kept := sections[:0]
	for i := range sections {
		s := sections[i]
		switch s.Name {
		case ".reloc", ".rsrc", ".pdata", ".tls":
			continue
		}
		if err := dumpSection(h, base, &s, outDir); err != nil {
			fmt.Printf("  %-10s FAILED: %v\n", s.Name, err)
			continue
		}
		fmt.Printf("  %-10s rva %#09x vsize %#09x -> %s (%d MiB read)\n",
			s.Name, s.RVA, s.Size, s.File, s.Got>>20)
		kept = append(kept, s)
	}

	j, _ := json.MarshalIndent(manifest{Pid: pid, Base: uint64(base), Size: size, Sections: kept}, "", "  ")
	if err := os.WriteFile(filepath.Join(outDir, "manifest.json"), j, 0o644); err != nil {
		fmt.Println("error:", err)
		os.Exit(1)
	}
	fmt.Println("wrote", filepath.Join(outDir, "manifest.json"))
}
