package main

import (
	"container/list"
	"sync"
	"time"
)

// Store keeps one immutable blob per ID. Only PUTs and full reads refresh LRU.
type Store struct {
	mu                sync.Mutex
	maxClip, maxTotal int64
	maxEntries        int
	maxAge            time.Duration
	now               func() time.Time
	total             int64
	lru               *list.List
	byID              map[string]*list.Element
}

type entry struct {
	id      string
	data    []byte
	expires time.Time // zero when expiration is disabled
}

type Stats struct {
	Entries int
	Bytes   int64
}

func NewStore(maxClip, maxTotal int64, maxEntries int, maxAge time.Duration) *Store {
	return &Store{maxClip: maxClip, maxTotal: maxTotal, maxEntries: maxEntries,
		maxAge: maxAge, now: time.Now, lru: list.New(), byID: make(map[string]*list.Element)}
}

func (s *Store) remove(el *list.Element) {
	e := s.lru.Remove(el).(*entry)
	delete(s.byID, e.id)
	s.total -= int64(len(e.data))
}

func (s *Store) expireLocked(now time.Time) {
	for _, el := range s.byID {
		if !el.Value.(*entry).expires.After(now) {
			s.remove(el)
		}
	}
}

func (s *Store) Expire() {
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.maxAge > 0 {
		s.expireLocked(s.now())
	}
}

// Put takes ownership of a validated blob, replacing both sections atomically.
func (s *Store) Put(id string, data []byte) (evicted int) {
	s.mu.Lock()
	defer s.mu.Unlock()
	if el := s.byID[id]; el != nil {
		s.remove(el)
	}
	e := &entry{id: id, data: data}
	if s.maxAge > 0 {
		now := s.now()
		e.expires = now.Add(s.maxAge)
		if s.total+int64(len(data)) > s.maxTotal || s.lru.Len() >= s.maxEntries {
			s.expireLocked(now)
		}
	}
	s.byID[id] = s.lru.PushFront(e)
	s.total += int64(len(data))
	for s.lru.Len() > 1 && (s.total > s.maxTotal || s.lru.Len() > s.maxEntries) {
		s.remove(s.lru.Back())
		evicted++
	}
	return evicted
}

// Get returns a snapshot. Callers must treat the returned bytes as read-only.
func (s *Store) Get(id string, touch bool) ([]byte, time.Time) {
	s.mu.Lock()
	defer s.mu.Unlock()
	el := s.byID[id]
	if el != nil {
		e := el.Value.(*entry)
		if e.expires.IsZero() || e.expires.After(s.now()) {
			if touch {
				s.lru.MoveToFront(el)
			}
			return e.data, e.expires
		}
		s.remove(el)
	}
	return nil, time.Time{}
}

func (s *Store) Stats() Stats {
	s.mu.Lock()
	defer s.mu.Unlock()
	return Stats{Entries: s.lru.Len(), Bytes: s.total}
}
