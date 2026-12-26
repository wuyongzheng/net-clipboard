package main

import (
	"bytes"
	"container/list"
	"log"
	"os"
	"sync"
	"time"
)

type limits struct {
	maxClip, maxMemory, maxTotal int64
	maxEntries                   int
	maxAge                       time.Duration
}

// Both FIFOs have their oldest entry at the front. Disk entries always
// precede memory entries in upload order. Reads never change either queue.
type Store struct {
	limits
	mu              sync.Mutex
	now             func() time.Time
	byID            map[string]*list.Element
	memory, disk    list.List
	resident, total int64
	file            *os.File
	free            freeList
}

type entry struct {
	id           string
	expires      time.Time
	data         []byte // nil on disk
	info         []byte // separate allocation only on disk
	size, offset int64
}

type Stats struct {
	Entries         int
	Bytes, Resident int64
}

func NewStore(l limits, file *os.File) *Store {
	s := &Store{limits: l, now: time.Now, byID: make(map[string]*list.Element), file: file}
	if file != nil {
		s.free = freeList{{0, l.maxTotal}}
	}
	return s
}

func (s *Store) oldest() *list.Element {
	if s.disk.Len() != 0 {
		return s.disk.Front()
	}
	return s.memory.Front()
}

// For disk entries return the index of the newly available space.
func (s *Store) remove(el *list.Element) int {
	e := el.Value.(*entry)
	delete(s.byID, e.id)
	s.total -= e.size
	if e.data == nil {
		s.disk.Remove(el)
		return s.free.release(e.offset, e.size)
	}
	s.memory.Remove(el)
	s.resident -= e.size
	return -1
}

func (s *Store) expireLocked(now time.Time) {
	// A common lifetime means expiration order equals upload order.
	for el := s.oldest(); el != nil; el = s.oldest() {
		if el.Value.(*entry).expires.After(now) {
			break
		}
		s.remove(el)
	}
}

func (s *Store) Expire() {
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.maxAge > 0 {
		s.expireLocked(s.now())
	}
}

// offload moves the oldest memory clip. The caller holds mu throughout
// disk I/O so no reader can see a partially overwritten region.
func (s *Store) offload() (evicted int) {
	el := s.memory.Front()
	e := el.Value.(*entry)
	offset, ok := s.free.allocate(e.size)
	for !ok {
		// Fragmentation: only the newly freed region can now fit.
		// Even an empty disk fits any one clip (maxClip <= maxTotal).
		i := s.remove(s.disk.Front())
		evicted++
		if s.free[i].size >= e.size {
			offset, ok = s.free.take(i, e.size), true
		}
	}
	if _, err := s.file.WriteAt(e.data, offset); err != nil {
		s.free.release(offset, e.size)
		s.remove(el)
		log.Printf("warning: offload failed, discarded one clip: %v", err)
		return evicted + 1
	}
	e.info = bytes.Clone(e.info) // do not retain the original backing array
	e.offset = offset
	e.data = nil
	s.resident -= e.size
	s.memory.Remove(el)
	s.byID[e.id] = s.disk.PushBack(e)
	return evicted
}

// Put takes ownership of a validated blob, replacing both sections atomically.
func (s *Store) Put(id string, data []byte) (evicted int) {
	s.mu.Lock()
	defer s.mu.Unlock()
	if el := s.byID[id]; el != nil {
		s.remove(el)
	}
	e := &entry{id: id, data: data, info: metadata(data), size: int64(len(data))}
	if s.maxAge > 0 {
		now := s.now()
		s.expireLocked(now)
		e.expires = now.Add(s.maxAge)
	}
	// Evict before offloading so we never write a clip just to discard it.
	for s.total > s.maxTotal-e.size || len(s.byID) >= s.maxEntries {
		s.remove(s.oldest())
		evicted++
	}
	s.byID[id] = s.memory.PushBack(e)
	s.total += e.size
	s.resident += e.size
	for s.resident > s.maxMemory {
		evicted += s.offload()
	}
	return evicted
}

// Get returns an immutable snapshot. Network writes happen after unlocking.
func (s *Store) Get(id string, infoOnly bool) ([]byte, time.Time, error) {
	s.mu.Lock()
	defer s.mu.Unlock()
	el := s.byID[id]
	if el == nil {
		return nil, time.Time{}, nil
	}
	e := el.Value.(*entry)
	if !e.expires.IsZero() && !e.expires.After(s.now()) {
		s.remove(el)
		return nil, time.Time{}, nil
	}
	if infoOnly {
		return e.info, e.expires, nil
	}
	data := e.data
	if data == nil {
		data = make([]byte, e.size)
		if _, err := s.file.ReadAt(data, e.offset); err != nil {
			s.remove(el)
			return nil, time.Time{}, err
		}
	}
	return data, e.expires, nil
}

func (s *Store) Stats() Stats {
	s.mu.Lock()
	defer s.mu.Unlock()
	return Stats{Entries: len(s.byID), Bytes: s.total, Resident: s.resident}
}
