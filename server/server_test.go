package main

import (
	"bytes"
	"io"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
)

func id(c byte) string { return strings.Repeat(string(c), idLen) }

func TestStoreLRU(t *testing.T) {
	s := NewStore(10, 25, 3)
	s.Put(id('a'), make([]byte, 10))
	s.Put(id('b'), make([]byte, 10))
	s.Get(id('a')) // a is now more recent than b
	if n := s.Put(id('c'), make([]byte, 10)); n != 1 {
		t.Fatalf("evicted %d, want 1", n)
	}
	if _, ok := s.Get(id('b')); ok {
		t.Fatal("b should have been evicted")
	}
	if _, ok := s.Get(id('a')); !ok {
		t.Fatal("a should still be present")
	}
	if st := s.Stats(); st.Entries != 2 || st.Bytes != 20 {
		t.Fatalf("stats %+v", st)
	}
}

func TestStoreReplace(t *testing.T) {
	s := NewStore(10, 100, 10)
	s.Put(id('a'), []byte("one"))
	s.Put(id('a'), []byte("second"))
	d, _ := s.Get(id('a'))
	if string(d) != "second" {
		t.Fatalf("got %q", d)
	}
	if st := s.Stats(); st.Entries != 1 || st.Bytes != 6 {
		t.Fatalf("stats %+v", st)
	}
}

func TestStoreMaxEntries(t *testing.T) {
	s := NewStore(10, 1000, 2)
	s.Put(id('a'), []byte("1"))
	s.Put(id('b'), []byte("2"))
	s.Put(id('c'), []byte("3"))
	if _, ok := s.Get(id('a')); ok {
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
	h := NewHandler(NewStore(8, 100, 10))
	p := "/v1/clip/" + id('1')

	if code, _, _ := do(t, h, "GET", p, nil); code != 404 {
		t.Fatalf("GET missing: %d", code)
	}
	if code, _, _ := do(t, h, "PUT", p, []byte("hello")); code != 204 {
		t.Fatalf("PUT: %d", code)
	}
	code, body, hdr := do(t, h, "GET", p, nil)
	if code != 200 || string(body) != "hello" {
		t.Fatalf("GET: %d %q", code, body)
	}
	if hdr.Get("Cache-Control") != "no-store" {
		t.Fatalf("Cache-Control %q", hdr.Get("Cache-Control"))
	}
	if code, _, _ := do(t, h, "PUT", p, []byte("123456789")); code != 413 {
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
	srv := httptest.NewServer(NewHandler(NewStore(1000, 10000, 10)))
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
