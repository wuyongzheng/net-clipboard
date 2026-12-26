package main

import (
	"bytes"
	"math/rand"
	"os"
	"slices"
	"strings"
	"testing"
	"time"
)

// Compare against an independent byte map, including tiny holes and exact fits.
func TestFirstFit(t *testing.T) {
	const capacity = 513
	free := freeList{{0, capacity}}
	var live []extent
	var used [capacity]bool
	rng := rand.New(rand.NewSource(1))
	for step := 0; step < 10000; step++ {
		if len(live) > 0 && rng.Intn(2) == 0 {
			i := rng.Intn(len(live))
			r := live[i]
			free.release(r.offset, r.size)
			clear(used[r.offset : r.offset+r.size])
			live = slices.Delete(live, i, i+1)
		} else {
			size := rng.Intn(100) + 1
			want, run := -1, 0
			for i, busy := range used {
				if busy {
					run = 0
				} else {
					run++
					if run == size {
						want = i + 1 - size
						break
					}
				}
			}
			offset, ok := free.allocate(int64(size))
			if ok != (want >= 0) || ok && int(offset) != want {
				t.Fatalf("step %d: allocate(%d) = %d,%v, want %d", step, size, offset, ok, want)
			}
			if ok {
				live = append(live, extent{offset, int64(size)})
				for i := want; i < want+size; i++ {
					used[i] = true
				}
			}
		}
		if len(free) > len(live)+1 {
			t.Fatal("too many free extents")
		}
	}
	for _, r := range live {
		free.release(r.offset, r.size)
	}
	if !slices.Equal(free, freeList{{0, capacity}}) {
		t.Fatal(free)
	}
}

func diskStore(t *testing.T, memory, total int64) *Store {
	t.Helper()
	dir := t.TempDir()
	f, err := openOffload(dir)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { f.Close() })
	if files, err := os.ReadDir(dir); err != nil || len(files) != 0 {
		t.Fatal("offload file still linked", err)
	}
	return NewStore(limits{maxClip: memory, maxMemory: memory, maxTotal: total, maxEntries: 100}, f)
}

func TestDiskFIFO(t *testing.T) {
	s := diskStore(t, 200, 400)
	s.maxAge = time.Minute
	now := time.Unix(1700000000, 0)
	s.now = func() time.Time { return now }
	h := NewHandler(s)
	p := "/v1/clip/" + id('a')
	blob := testBlob(44) // exactly 100 bytes
	if code, _, _ := do(t, h, "PUT", p, blob); code != 204 {
		t.Fatal(code)
	}
	now = now.Add(time.Second)
	for _, c := range []byte("bcd") {
		s.Put(id(c), testBlob(44))
	}
	if st := s.Stats(); st != (Stats{Entries: 4, Bytes: 400, Resident: 200}) {
		t.Fatal(st)
	}
	for path, want := range map[string][]byte{p: blob, p + "/info": blob[8:52]} {
		code, got, hdr := do(t, h, "GET", path, nil)
		if code != 200 || !bytes.Equal(got, want) || hdr.Get("X-Net-Clipboard-Expires") != "1700000060" {
			t.Fatal(code, hdr)
		}
	}
	if n := s.Put(id('e'), testBlob(44)); n != 1 {
		t.Fatal(n)
	}
	if code, _, _ := do(t, h, "GET", p, nil); code != 404 {
		t.Fatal("disk read changed FIFO")
	}
	now = now.Add(time.Second)
	s.Put(id('b'), testBlob(45)) // replace a disk clip and offload another
	now = now.Add(59 * time.Second)
	s.Expire()
	if s.Stats() != (Stats{Entries: 1, Bytes: 101, Resident: 101}) || !slices.Equal(s.free, freeList{{0, 400}}) {
		t.Fatal(s.Stats(), s.free)
	}
}

func TestFragmentedOffload(t *testing.T) {
	s := diskStore(t, 250, 600)
	// Build alternating free and live 100-byte regions, with the oldest
	// remaining clip between two holes.
	for _, c := range []byte("abcdef") {
		s.Put(id(c), testBlob(44))
		s.offload()
	}
	for _, c := range []byte("ace") {
		s.remove(s.byID[id(c)])
	}
	blob := testBlob(194)
	s.Put(id('g'), blob)
	if n := s.offload(); n != 1 || s.byID[id('b')] != nil {
		t.Fatal("expected just b to be evicted", n)
	}
	if !slices.Equal(s.free, freeList{{250, 50}, {400, 100}}) {
		t.Fatal(s.free)
	}
	if data, _, err := s.Get(id('g'), false); err != nil || !bytes.Equal(data, blob) {
		t.Fatal("bad disk data", err)
	}
}

func TestDiskFailure(t *testing.T) {
	s := diskStore(t, 100, 400)
	s.Put(id('a'), testBlob(44))
	s.Put(id('b'), testBlob(44))
	h := NewHandler(s)
	p := "/v1/clip/" + id('a')
	if err := s.file.Close(); err != nil {
		t.Fatal(err)
	}
	if code, data, _ := do(t, h, "GET", p+"/info", nil); code != 200 || !bytes.Equal(data, testBlob(44)[8:52]) {
		t.Fatal("info required disk access")
	}
	for _, want := range []int{500, 404} {
		if code, _, _ := do(t, h, "GET", p, nil); code != want {
			t.Fatal(code)
		}
	}
	for _, c := range []byte("cd") {
		path := "/v1/clip/" + id(c)
		if code, _, _ := do(t, h, "PUT", path, testBlob(44)); code != 204 {
			t.Fatal(code)
		}
		if code, _, _ := do(t, h, "GET", path, nil); code != 200 {
			t.Fatal(code)
		}
		if s.Stats() != (Stats{Entries: 1, Bytes: 100, Resident: 100}) || !slices.Equal(s.free, freeList{{0, 400}}) {
			t.Fatal(s.Stats(), s.free)
		}
	}
	f, err := openOffload(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	s.file = f
	s.Put(id('e'), testBlob(44))
	if s.disk.Len() != 1 {
		t.Fatal("offload did not resume")
	}
	defer f.Close()
}

func TestConcurrentReplacement(t *testing.T) {
	s := diskStore(t, 100, 400)
	blob := testBlob(44)
	for _, c := range []byte("abcd") {
		t.Run(string(c), func(t *testing.T) {
			t.Parallel()
			for i := 0; i < 100; i++ {
				b := bytes.Clone(blob)
				b[8], b[99] = c, byte(i)
				s.Put(id(c), b)
				got, _, err := s.Get(id(c), false)
				if err != nil || !bytes.Equal(got, b) {
					t.Fatal("inconsistent snapshot", err)
				}
			}
		})
	}
}

func TestLimits(t *testing.T) {
	for _, n := range []int{0, 1, 10000, 10001, 100000, 100001} {
		l := limits{maxClip: 66, maxMemory: 100, maxTotal: 132, maxEntries: n}
		if (l.validate("dir") == nil) != (n >= 1 && n <= 100000) {
			t.Fatal(n)
		}
		if n > 1 && l.bookkeeping() != 2048 {
			t.Fatal(l.bookkeeping())
		}
	}
	if _, err := parseSize("8589934593G"); err == nil {
		t.Fatal("size overflow")
	}
	b := testBlob(29)[:66]
	if len(b) != minBlobSize || metadata(b) == nil || metadata(b[:65]) != nil {
		t.Fatal("minimum blob size")
	}
	l := limits{maxClip: 100, maxMemory: 100, maxTotal: 200, maxEntries: 1}
	if err := l.validate(""); err == nil || !strings.Contains(err.Error(), "offload-dir") {
		t.Fatal(err)
	}
	for _, memory := range []int64{99, 201} {
		l.maxMemory = memory
		if l.validate("dir") == nil {
			t.Fatal(memory)
		}
	}
}
