package main

import (
	"bytes"
	"io"
	"log"
	"net"
	"net/http"
	"strconv"
	"strings"
	"time"
)

// The standard logger writes a complete record, including its final newline,
// in one call. Escape control bytes and non-ASCII text even in diagnostics.
type asciiLog struct{ out io.Writer }

func (w asciiLog) Write(p []byte) (int, error) {
	line := bytes.TrimSuffix(p, []byte("\n"))
	for _, c := range line {
		if c < ' ' || c > '~' {
			quoted := strconv.QuoteToASCII(string(line))
			_, err := io.WriteString(w.out, quoted[1:len(quoted)-1]+"\n")
			if err != nil {
				return 0, err
			}
			return len(p), nil
		}
	}
	return w.out.Write(p)
}

// Trust one local reverse proxy for logging only. Apache appends its
// observed address after any values supplied by the client.
func clientIP(r *http.Request) string {
	host, _, err := net.SplitHostPort(r.RemoteAddr)
	if err != nil {
		host = r.RemoteAddr
	}
	peer := net.ParseIP(host)
	if peer == nil {
		return "-"
	}
	if peer.IsLoopback() {
		values := r.Header.Values("X-Forwarded-For")
		if len(values) > 0 {
			last := values[len(values)-1]
			last = last[strings.LastIndexByte(last, ',')+1:]
			if ip := net.ParseIP(strings.Trim(last, " \t")); ip != nil {
				return ip.String()
			}
		}
	}
	return peer.String()
}

func logPath(path string) string {
	// A clip route may have an unexpected prefix, method or suffix.
	const prefix = "/v1/clip/"
	const limit = 64
	for i := len(prefix); i < limit && i+idLen <= len(path); i++ {
		if path[i-len(prefix):i] == prefix && validID(path[i:i+idLen]) {
			path = path[:i+8] + path[i+idLen:]
		}
	}
	return path[:min(len(path), limit)]
}

func logDuration(d time.Duration) string {
	d = d.Round(time.Microsecond)
	if d < time.Millisecond {
		return strconv.FormatInt(d.Microseconds(), 10) + "us"
	}
	return d.String()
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

func logRequests(next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		start := time.Now()
		sw := &statusWriter{ResponseWriter: w}
		next.ServeHTTP(sw, r)
		elapsed := time.Since(start)
		log.Printf("%s %s %s in=%d out=%d status=%d %s",
			clientIP(r), r.Method, logPath(r.URL.Path), r.ContentLength, sw.bytes, sw.status,
			logDuration(elapsed))
	})
}
