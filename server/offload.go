package main

import (
	"os"
	"slices"
	"sort"
)

// The Linux kernel releases the unlinked file even if the server crashes.
// Probe a write now so an unusable directory fails startup.
func openOffload(dir string) (*os.File, error) {
	f, err := os.CreateTemp(dir, "net-clipboard-*")
	if err != nil {
		return nil, err
	}
	if err := os.Remove(f.Name()); err != nil {
		f.Close()
		return nil, err
	}
	if _, err := f.WriteAt([]byte{0}, 0); err != nil {
		f.Close()
		return nil, err
	}
	return f, nil
}

// Free extents are sorted by offset, disjoint and never adjacent. With n
// live disk clips there can be at most n+1 extents, regardless of file size.
type extent struct {
	offset, size int64
}

type freeList []extent

// allocate uses first fit. Each clip occupies exactly one contiguous region.
func (f *freeList) allocate(size int64) (int64, bool) {
	for i, r := range *f {
		if r.size >= size {
			return f.take(i, size), true
		}
	}
	return 0, false
}

func (f *freeList) take(i int, size int64) int64 {
	r := &(*f)[i]
	offset := r.offset
	r.offset += size
	r.size -= size
	if r.size == 0 {
		*f = slices.Delete(*f, i, i+1)
	}
	return offset
}

// release returns the index of the merged region.
func (f *freeList) release(offset, size int64) int {
	a := *f
	i := sort.Search(len(a), func(i int) bool { return a[i].offset >= offset })
	if i > 0 && a[i-1].offset+a[i-1].size == offset {
		i--
		a[i].size += size
	} else if i < len(a) && offset+size == a[i].offset {
		a[i].offset = offset
		a[i].size += size
		return i
	} else {
		*f = slices.Insert(a, i, extent{offset, size})
		return i
	}
	if i+1 < len(a) && offset+size == a[i+1].offset {
		a[i].size += a[i+1].size
		*f = slices.Delete(a, i+1, i+2)
	}
	return i
}
