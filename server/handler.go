package main

import (
	"errors"
	"fmt"
	"io"
	"log"
	"net/http"
	"time"
)

// idLen is the length of a clip ID: 32 bytes as lowercase hex.
const idLen = 64

func validID(id string) bool {
	if len(id) != idLen {
		return false
	}
	for i := 0; i < len(id); i++ {
		c := id[i]
		if !(c >= '0' && c <= '9' || c >= 'a' && c <= 'f') {
			return false
		}
	}
	return true
}

// NewHandler returns the HTTP API:
//
//	GET  /             plain-text banner (for connectivity checks)
//	PUT  /v1/clip/{id} store the request body as the clip for id
//	GET  /v1/clip/{id} return the clip for id, 404 if none
func NewHandler(s *Store) http.Handler {
	mux := http.NewServeMux()
	mux.HandleFunc("GET /{$}", func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Content-Type", "text/plain; charset=utf-8")
		io.WriteString(w, "net-clipboard server\n")
	})
	mux.HandleFunc("GET /v1/clip/{id}", func(w http.ResponseWriter, r *http.Request) {
		id := r.PathValue("id")
		if !validID(id) {
			http.Error(w, "invalid id", http.StatusBadRequest)
			return
		}
		data, ok := s.Get(id)
		if !ok {
			http.Error(w, "no clip", http.StatusNotFound)
			return
		}
		h := w.Header()
		h.Set("Content-Type", "application/octet-stream")
		h.Set("Content-Length", fmt.Sprint(len(data)))
		h.Set("Cache-Control", "no-store")
		w.Write(data)
	})
	mux.HandleFunc("PUT /v1/clip/{id}", func(w http.ResponseWriter, r *http.Request) {
		id := r.PathValue("id")
		if !validID(id) {
			http.Error(w, "invalid id", http.StatusBadRequest)
			return
		}
		if r.ContentLength > s.maxClip {
			http.Error(w, "clip too large", http.StatusRequestEntityTooLarge)
			return
		}
		data, err := io.ReadAll(http.MaxBytesReader(w, r.Body, s.maxClip))
		if err != nil {
			var mbe *http.MaxBytesError
			if errors.As(err, &mbe) {
				http.Error(w, "clip too large", http.StatusRequestEntityTooLarge)
			} else {
				http.Error(w, "read error", http.StatusBadRequest)
			}
			return
		}
		if len(data) == 0 {
			http.Error(w, "empty clip", http.StatusBadRequest)
			return
		}
		if n := s.Put(id, data); n > 0 {
			st := s.Stats()
			log.Printf("evicted %d clip(s); now %d clip(s), %d bytes", n, st.Entries, st.Bytes)
		}
		w.WriteHeader(http.StatusNoContent)
	})
	return mux
}

type statusWriter struct {
	http.ResponseWriter
	status int
	bytes  int64
}

func (w *statusWriter) WriteHeader(code int) {
	w.status = code
	w.ResponseWriter.WriteHeader(code)
}

func (w *statusWriter) Write(b []byte) (int, error) {
	if w.status == 0 {
		w.status = http.StatusOK
	}
	n, err := w.ResponseWriter.Write(b)
	w.bytes += int64(n)
	return n, err
}

// logRequests logs one line per request. Only the first 8 characters of a
// clip ID are logged.
func logRequests(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		start := time.Now()
		sw := &statusWriter{ResponseWriter: w}
		next.ServeHTTP(sw, r)
		path := r.URL.Path
		if len(path) > 17 {
			path = path[:17] + "…"
		}
		log.Printf("%s %s %s in=%d out=%d status=%d %s",
			r.RemoteAddr, r.Method, path, r.ContentLength, sw.bytes, sw.status,
			time.Since(start).Round(time.Millisecond))
	})
}
