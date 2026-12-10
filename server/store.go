package main

import (
	"container/list"
	"sync"
)

// Store keeps at most one opaque (encrypted) clip per ID, in memory only.
// When a limit is exceeded, the least recently used clips are evicted.
// "Used" means written or read.
type Store struct {
	mu         sync.Mutex
	maxClip    int64
	maxTotal   int64
	maxEntries int
	total      int64
	lru        *list.List // front = most recently used; values are *entry
	byID       map[string]*list.Element
}

type entry struct {
	id   string
	data []byte // never modified after insertion
}

// Stats is a snapshot of store usage.
type Stats struct {
	Entries int
	Bytes   int64
}

func NewStore(maxClip, maxTotal int64, maxEntries int) *Store {
	return &Store{
		maxClip:    maxClip,
		maxTotal:   maxTotal,
		maxEntries: maxEntries,
		lru:        list.New(),
		byID:       make(map[string]*list.Element),
	}
}

// Put stores data under id, replacing any previous clip. It returns the
// number of other clips evicted to make room. The caller must have checked
// len(data) <= maxClip. Put takes ownership of data.
func (s *Store) Put(id string, data []byte) (evicted int) {
	s.mu.Lock()
	defer s.mu.Unlock()
	if el, ok := s.byID[id]; ok {
		e := el.Value.(*entry)
		s.total -= int64(len(e.data))
		e.data = data
		s.total += int64(len(data))
		s.lru.MoveToFront(el)
	} else {
		s.byID[id] = s.lru.PushFront(&entry{id: id, data: data})
		s.total += int64(len(data))
	}
	for s.lru.Len() > 1 && (s.total > s.maxTotal || s.lru.Len() > s.maxEntries) {
		el := s.lru.Back()
		e := el.Value.(*entry)
		s.lru.Remove(el)
		delete(s.byID, e.id)
		s.total -= int64(len(e.data))
		evicted++
	}
	return evicted
}

// Get returns the clip stored under id and marks it as recently used.
// The returned slice must not be modified.
func (s *Store) Get(id string) ([]byte, bool) {
	s.mu.Lock()
	defer s.mu.Unlock()
	el, ok := s.byID[id]
	if !ok {
		return nil, false
	}
	s.lru.MoveToFront(el)
	return el.Value.(*entry).data, true
}

func (s *Store) Stats() Stats {
	s.mu.Lock()
	defer s.mu.Unlock()
	return Stats{Entries: s.lru.Len(), Bytes: s.total}
}
