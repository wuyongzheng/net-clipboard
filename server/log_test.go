package main

import (
	"bytes"
	"log"
	"net/http/httptest"
	"strings"
	"testing"
	"time"
)

func TestClientIP(t *testing.T) {
	for _, tc := range []struct {
		peer      string
		forwarded []string
		want      string
	}{
		{"192.0.2.1:8888", nil, "192.0.2.1"},
		{"192.0.2.1:8888", []string{"203.0.113.2"}, "192.0.2.1"},
		{"[2001:db8::1]:8888", []string{"203.0.113.2"}, "2001:db8::1"},
		{"127.0.0.1:1234", nil, "127.0.0.1"},
		{"127.0.0.1:1234", []string{"203.0.113.2"}, "203.0.113.2"},
		{"127.0.0.2:1234", []string{"192.0.2.1, 203.0.113.2 "}, "203.0.113.2"},
		{"[::1]:1234", []string{"192.0.2.1", "192.0.2.2,\t2001:db8::3"}, "2001:db8::3"},
		{"[::1]:1234", []string{"192.0.2.1, invalid"}, "::1"},
		{"127.0.0.1:1234", []string{"192.0.2.1,"}, "127.0.0.1"},
	} {
		r := httptest.NewRequest("GET", "/", nil)
		r.RemoteAddr = tc.peer
		r.Header["X-Forwarded-For"] = tc.forwarded
		if got := clientIP(r); got != tc.want {
			t.Errorf("peer %q forwarded %q: got %q, want %q", tc.peer, tc.forwarded, got, tc.want)
		}
	}
}

func TestLogDuration(t *testing.T) {
	for d, want := range map[time.Duration]string{
		0:          "0us",
		82499:      "82us",
		82500:      "83us",
		999500:     "1ms",
		1234567:    "1.235ms",
		2351000000: "2.351s",
	} {
		if got := logDuration(d); got != want {
			t.Errorf("%v: got %q, want %q", d, got, want)
		}
	}
}

func TestLogRequests(t *testing.T) {
	var buf bytes.Buffer
	old := log.Writer()
	log.SetOutput(asciiLog{&buf})
	defer log.SetOutput(old)

	h := logRequests(NewHandler(memoryStore(128, 1000, 10, 0)))
	clip := "/v1/clip/12345678" + strings.Repeat("a", 56)
	prefix := "/" + strings.Repeat("b", 62)
	for _, tc := range []struct{ path, want string }{
		{"/", "/"},
		{clip, "/v1/clip/12345678"},
		{clip + "/info?secret", "/v1/clip/12345678/info"},
		{clip + "/extra", "/v1/clip/12345678/extra"},
		{"/prefix" + clip, "/prefix/v1/clip/12345678"},
		{prefix + "cd", prefix + "c"},
		{prefix + "%E4%B8%AD", prefix + `\xe4`},
		{"/%E4%B8%AD%0D%0A%00", `/\u4e2d\r\n\x00`},
	} {
		buf.Reset()
		req := httptest.NewRequest("GET", tc.path, nil)
		req.RemoteAddr = "127.0.0.1:48458"
		req.Header.Set("X-Forwarded-For", "192.0.2.1, 203.0.113.42")
		h.ServeHTTP(httptest.NewRecorder(), req)
		line := buf.String()
		if !strings.Contains(line, "203.0.113.42 GET "+tc.want+" in=0 out=") || strings.Contains(line, "secret") {
			t.Errorf("path %q: unexpected log %q", tc.path, line)
		}
		if !strings.HasSuffix(line, "\n") || strings.IndexFunc(strings.TrimSuffix(line, "\n"), func(r rune) bool {
			return r < ' ' || r > '~'
		}) != -1 {
			t.Errorf("expected one printable ASCII line, got %q", line)
		}
	}
}
