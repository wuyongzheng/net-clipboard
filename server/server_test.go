package main

import (
	"bytes"
	"encoding/binary"
	"io"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"
)

func id(c byte) string { return strings.Repeat(string(c), idLen) }

func memoryStore(clip, total int64, entries int, age time.Duration) *Store {
	return NewStore(limits{maxClip: clip, maxMemory: total, maxTotal: total, maxEntries: entries, maxAge: age}, nil)
}

func TestStoreFIFO(t *testing.T) {
	s := memoryStore(10, 25, 3, 0)
	s.Put(id('a'), make([]byte, 10))
	s.Put(id('b'), make([]byte, 10))
	s.Get(id('a'), false) // fetching a must leave it oldest
	if n := s.Put(id('c'), make([]byte, 10)); n != 1 {
		t.Fatalf("evicted %d, want 1", n)
	}
	if got, _, _ := s.Get(id('a'), false); got != nil {
		t.Fatal("a should have been evicted")
	}
	if got, _, _ := s.Get(id('b'), false); got == nil {
		t.Fatal("b should still be present")
	}
	if st := s.Stats(); st.Entries != 2 || st.Bytes != 20 {
		t.Fatalf("stats %+v", st)
	}
}

func TestStoreReplace(t *testing.T) {
	s := memoryStore(10, 100, 10, 0)
	s.Put(id('a'), []byte("one"))
	s.Put(id('a'), []byte("second"))
	d, _, _ := s.Get(id('a'), false)
	if string(d) != "second" {
		t.Fatalf("got %q", d)
	}
	if st := s.Stats(); st.Entries != 1 || st.Bytes != 6 {
		t.Fatalf("stats %+v", st)
	}
}

func TestStoreMaxEntries(t *testing.T) {
	s := memoryStore(10, 1000, 2, 0)
	s.Put(id('a'), []byte("1"))
	s.Put(id('b'), []byte("2"))
	s.Put(id('c'), []byte("3"))
	if got, _, _ := s.Get(id('a'), false); got != nil {
		t.Fatal("a should have been evicted")
	}
}

func do(t *testing.T, h http.Handler, method, path string, body []byte) (int, []byte, http.Header) {
	t.Helper()
	var r io.Reader
	if body != nil {
		r = bytes.NewReader(body)
	}
	req := httptest.NewRequest(method, path, r)
	rec := httptest.NewRecorder()
	h.ServeHTTP(rec, req)
	if rec.Header().Get(MarkerHeader) != "1" {
		t.Errorf("%s %s: status %d without %s header", method, path, rec.Code, MarkerHeader)
	}
	return rec.Code, rec.Body.Bytes(), rec.Header()
}

func TestHandler(t *testing.T) {
	blob := testBlob(60)
	h := NewHandler(memoryStore(128, 1000, 10, 0))
	p := "/v1/clip/" + id('1')

	if code, _, _ := do(t, h, "GET", p, nil); code != 404 {
		t.Fatalf("GET missing: %d", code)
	}
	if code, _, _ := do(t, h, "PUT", p, blob); code != 204 {
		t.Fatalf("PUT: %d", code)
	}
	code, body, hdr := do(t, h, "GET", p, nil)
	if code != 200 || !bytes.Equal(body, blob) {
		t.Fatalf("GET: %d %q", code, body)
	}
	if hdr.Get("Cache-Control") != "no-store" {
		t.Fatalf("Cache-Control %q", hdr.Get("Cache-Control"))
	}
	if code, _, _ := do(t, h, "PUT", p, make([]byte, 129)); code != 413 {
		t.Fatalf("PUT too large: %d", code)
	}
	if code, _, _ := do(t, h, "PUT", p, []byte{}); code != 400 {
		t.Fatalf("PUT empty: %d", code)
	}
	if code, _, _ := do(t, h, "GET", "/v1/clip/"+strings.Repeat("A", idLen), nil); code != 400 {
		t.Fatalf("GET uppercase id: %d", code)
	}
	if code, _, _ := do(t, h, "GET", "/v1/clip/abc", nil); code != 400 {
		t.Fatalf("GET short id: %d", code)
	}
	if code, _, _ := do(t, h, "POST", p, []byte("x")); code != 405 {
		t.Fatalf("POST: %d", code)
	}
	if code, _, _ := do(t, h, "DELETE", p, nil); code != 405 {
		t.Fatalf("DELETE: %d", code)
	}
	if code, body, _ := do(t, h, "GET", "/", nil); code != 200 || !strings.Contains(string(body), "net-clipboard") {
		t.Fatalf("GET /: %d %q", code, body)
	}
	if code, _, _ := do(t, h, "GET", "/nope", nil); code != 404 {
		t.Fatalf("GET /nope: %d", code)
	}
}

func TestParseSize(t *testing.T) {
	for in, want := range map[string]int64{"10": 10, "2k": 2048, "32M": 32 << 20, "1G": 1 << 30} {
		if got, err := parseSize(in); err != nil || got != want {
			t.Errorf("parseSize(%q) = %d, %v", in, got, err)
		}
	}
	for _, in := range []string{"", "M", "-1", "0", "1T"} {
		if _, err := parseSize(in); err == nil {
			t.Errorf("parseSize(%q) succeeded", in)
		}
	}
}

// An oversized upload over a real connection gets the 413, whether or not
// the size is announced in advance. (Go's client tolerates an early answer;
// WinINet does not, which `make e2e` checks.)
func TestOversizedUploadGets413(t *testing.T) {
	srv := httptest.NewServer(NewHandler(memoryStore(1000, 10000, 10, 0)))
	defer srv.Close()
	for _, chunked := range []bool{false, true} {
		var body io.Reader = bytes.NewReader(make([]byte, 4<<20))
		if chunked {
			body = io.MultiReader(body) // hides the length: chunked encoding
		}
		req, _ := http.NewRequest("PUT", srv.URL+"/v1/clip/"+id('a'), body)
		resp, err := http.DefaultClient.Do(req)
		if err != nil {
			t.Fatalf("chunked=%v: %v", chunked, err)
		}
		resp.Body.Close()
		if resp.StatusCode != 413 {
			t.Fatalf("chunked=%v: status %d", chunked, resp.StatusCode)
		}
	}
}

func testBlob(n int) []byte {
	b := make([]byte, 8+n+48)
	copy(b, "NCB2")
	binary.LittleEndian.PutUint32(b[4:], uint32(n))
	for i := 8; i < len(b); i++ {
		b[i] = byte(i)
	}
	return b
}

func TestInfo(t *testing.T) {
	s := memoryStore(1024, 2048, 2, 0)
	h := NewHandler(s)
	p := "/v1/clip/" + id('a')
	blob := testBlob(512)
	if code, _, _ := do(t, h, "PUT", p, blob); code != 204 {
		t.Fatal(code)
	}
	for _, bad := range [][]byte{[]byte("NCB1"), testBlob(513), testBlob(0), testBlob(28), blob[:519], blob[:548]} {
		if code, _, _ := do(t, h, "PUT", p, bad); code != 400 {
			t.Fatal(code)
		}
	}
	s.Put(id('b'), blob)
	code, body, hdr := do(t, h, "GET", p+"/info", nil)
	if code != 200 || !bytes.Equal(body, blob[8:520]) || hdr.Get("Content-Length") != "512" ||
		hdr.Get("X-Net-Clipboard-Expires") != "" || hdr.Get("Cache-Control") != "no-store" {
		t.Fatal(code, hdr)
	}
	s.Put(id('c'), blob)
	if code, _, _ := do(t, h, "GET", p+"/info", nil); code != 404 {
		t.Fatal("info changed FIFO order")
	}
}

func TestExpiration(t *testing.T) {
	now := time.Unix(1700000000, 0)
	s := memoryStore(1024, 2048, 2, time.Hour)
	s.now = func() time.Time { return now }
	h := NewHandler(s)
	p := "/v1/clip/" + id('a')
	s.Put(id('a'), testBlob(40))
	now = now.Add(30 * time.Minute)
	for _, path := range []string{p, p + "/info"} {
		code, _, hdr := do(t, h, "GET", path, nil)
		if code != 200 || hdr.Get("X-Net-Clipboard-Expires") != "1700003600" {
			t.Fatal(code, hdr)
		}
	}
	now = now.Add(30 * time.Minute)
	for _, path := range []string{p + "/info", p} {
		if code, _, _ := do(t, h, "GET", path, nil); code != 404 {
			t.Fatal(code)
		}
	}
	s.Put(id('a'), testBlob(40))
	now = now.Add(time.Minute)
	s.Put(id('a'), testBlob(45))
	now = now.Add(59 * time.Minute)
	s.Expire()
	if s.Stats().Entries != 1 {
		t.Fatal("replacement expired early")
	}
	now = now.Add(time.Minute)
	s.Expire()
	if s.Stats() != (Stats{}) {
		t.Fatal(s.Stats())
	}
}
