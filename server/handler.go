package main

import (
	"encoding/binary"
	"fmt"
	"io"
	"log"
	"net/http"
	"time"
)

// An oversized upload is read and discarded up to this size so that the
// client receives the 413; beyond it the connection is closed.
const maxDrain = 1 << 30

// MarkerHeader is set on every response of this server. Clients treat a
// response without it as coming from something in between (a proxy's
// redirect, warning or block page), see docs/protocol.md.
const MarkerHeader = "X-Net-Clipboard"

const rootPage = `<!DOCTYPE html>
<html><head><meta charset="utf-8"><title>net-clipboard server</title></head>
<body><h1>net-clipboard server is reachable</h1>
<p>You can close this tab and fetch again.</p></body></html>
`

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

// NCB2 framing only. Each section needs a nonce, tag and at least one byte.
const sectionOverhead = 12 + 16
const minBlobSize = 8 + 2*(sectionOverhead+1)

func metadata(data []byte) []byte {
	if len(data) < minBlobSize || string(data[:4]) != "NCB2" {
		return nil
	}
	n := int(binary.LittleEndian.Uint32(data[4:8]))
	if n <= sectionOverhead || n > 512 || len(data) <= 8+n+sectionOverhead {
		return nil
	}
	return data[8 : 8+n]
}

// NewHandler returns the HTTP API:
//
//	GET  /             HTML page (for checks and proxy confirmations in a browser)
//	PUT  /v1/clip/{id} store the request body as the clip for id
//	GET  /v1/clip/{id}/info return only the encrypted metadata
//	GET  /v1/clip/{id} return the clip for id, 404 if none
func NewHandler(s *Store) http.Handler {
	mux := http.NewServeMux()
	mux.HandleFunc("GET /{$}", func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("Content-Type", "text/html; charset=utf-8")
		w.Header().Set("Cache-Control", "no-store")
		io.WriteString(w, rootPage)
	})
	get := func(w http.ResponseWriter, r *http.Request, info bool) {
		id := r.PathValue("id")
		if !validID(id) {
			http.Error(w, "invalid id", http.StatusBadRequest)
			return
		}
		data, expires, err := s.Get(id, info)
		if err != nil {
			log.Printf("warning: offload read failed, discarded one clip: %v", err)
			http.Error(w, "storage read error", http.StatusInternalServerError)
			return
		}
		if data == nil {
			http.Error(w, "no clip", http.StatusNotFound)
			return
		}
		h := w.Header()
		if !expires.IsZero() {
			h.Set("X-Net-Clipboard-Expires", fmt.Sprint(expires.Unix()))
		}
		h.Set("Content-Type", "application/octet-stream")
		h.Set("Content-Length", fmt.Sprint(len(data)))
		h.Set("Cache-Control", "no-store")
		w.Write(data)
	}
	mux.HandleFunc("GET /v1/clip/{id}", func(w http.ResponseWriter, r *http.Request) { get(w, r, false) })
	mux.HandleFunc("GET /v1/clip/{id}/info", func(w http.ResponseWriter, r *http.Request) { get(w, r, true) })
	mux.HandleFunc("PUT /v1/clip/{id}", func(w http.ResponseWriter, r *http.Request) {
		id := r.PathValue("id")
		if !validID(id) {
			http.Error(w, "invalid id", http.StatusBadRequest)
			return
		}
		var data []byte
		var err error
		if r.ContentLength <= s.maxClip {
			// Allocate once for ordinary clients. Avoid a huge speculative
			// allocation for unusual server limits or an unknown length.
			if r.ContentLength >= 0 && r.ContentLength <= 32<<20 {
				data = make([]byte, r.ContentLength)
				_, err = io.ReadFull(r.Body, data)
			} else {
				data, err = io.ReadAll(io.LimitReader(r.Body, s.maxClip+1))
			}
			if err != nil {
				http.Error(w, "read error", http.StatusBadRequest)
				return
			}
		}
		if r.ContentLength > s.maxClip || int64(len(data)) > s.maxClip {
			// Read the rest before answering: a client still sending when
			// the connection closes sees a reset instead of the 413.
			io.CopyN(io.Discard, r.Body, maxDrain)
			http.Error(w, "clip too large", http.StatusRequestEntityTooLarge)
			return
		}
		if metadata(data) == nil {
			http.Error(w, "invalid NCB2 framing", http.StatusBadRequest)
			return
		}
		if n := s.Put(id, data); n > 0 {
			st := s.Stats()
			log.Printf("evicted %d clip(s); now %d clip(s), memory=%d disk=%d bytes", n, st.Entries, st.Resident, st.Bytes-st.Resident)
		}
		w.WriteHeader(http.StatusNoContent)
	})
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set(MarkerHeader, "1")
		mux.ServeHTTP(w, r)
	})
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
