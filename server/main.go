// Command net-clipboard-server stores one encrypted clip per ID and
// serves it over HTTP and/or HTTPS. See README.md and docs/protocol.md.
package main

import (
	"flag"
	"fmt"
	"log"
	"math"
	"net/http"
	"os"
	"strconv"
	"strings"
	"time"
)

// The build supplies the Git version with -ldflags -X.
var version = "dev"

// parseSize parses a byte count with an optional K, M or G suffix (powers
// of 1024), e.g. "512M".
func parseSize(s string) (int64, error) {
	mult := int64(1)
	t := strings.ToUpper(strings.TrimSpace(s))
	switch {
	case strings.HasSuffix(t, "K"):
		mult, t = 1<<10, t[:len(t)-1]
	case strings.HasSuffix(t, "M"):
		mult, t = 1<<20, t[:len(t)-1]
	case strings.HasSuffix(t, "G"):
		mult, t = 1<<30, t[:len(t)-1]
	}
	n, err := strconv.ParseInt(t, 10, 64)
	if err != nil || n <= 0 || n > math.MaxInt64/mult {
		return 0, fmt.Errorf("invalid size %q", s)
	}
	return n * mult, nil
}

func (l limits) validate(dir string) error {
	if l.maxClip == math.MaxInt64 {
		return fmt.Errorf("-max-clip too large") // need one extra byte for chunked uploads
	}
	if l.maxMemory < l.maxClip || l.maxTotal < l.maxMemory {
		return fmt.Errorf("require -max-clip <= -max-memory <= -max-total")
	}
	if l.maxMemory < l.maxTotal && dir == "" {
		return fmt.Errorf("-offload-dir is required when -max-memory is less than -max-total")
	}
	if l.maxEntries < 1 || l.maxEntries > 100000 {
		return fmt.Errorf("-max-entries must be between 1 and 100000")
	}
	if l.maxAge < 0 {
		return fmt.Errorf("-max-age must be nonnegative")
	}
	return nil
}

// Allow roughly 1 KiB per reachable entry for the index, FIFO, metadata
// and free list. This is a planning estimate, not a reservation or RSS cap.
func (l limits) bookkeeping() int64 {
	return min(int64(l.maxEntries), l.maxTotal/minBlobSize) * 1024
}

func (l limits) logLimits() {
	estimate := l.bookkeeping()
	log.Printf("net-clipboard-server %s: max-clip=%d max-memory=%d max-total=%d max-entries=%d max-age=%s estimated-bookkeeping=%d bytes",
		version, l.maxClip, l.maxMemory, l.maxTotal, l.maxEntries, l.maxAge, estimate)
	if l.maxEntries > 10000 {
		log.Printf("warning: -max-entries %d can slow allocation and require about %d KiB of bookkeeping", l.maxEntries, estimate/1024)
	}
	if estimate > l.maxMemory {
		log.Printf("warning: estimated bookkeeping (%d KiB) exceeds -max-memory, which covers only resident blobs. Consider reducing -max-entries", estimate/1024)
	}
}

func newServer(addr string, h http.Handler) *http.Server {
	return &http.Server{
		Addr:              addr,
		Handler:           h,
		ReadHeaderTimeout: 10 * time.Second,
		ReadTimeout:       5 * time.Minute,
		WriteTimeout:      5 * time.Minute,
		IdleTimeout:       2 * time.Minute,
		MaxHeaderBytes:    16 << 10,
	}
}

func main() {
	log.SetOutput(asciiLog{os.Stderr})
	httpAddr := flag.String("http", "", "listen address for plain HTTP, e.g. :8080 (empty: disabled)")
	httpsAddr := flag.String("https", "", "listen address for HTTPS, e.g. :443 (empty: disabled; needs -cert and -key)")
	certFile := flag.String("cert", "", "TLS certificate chain file (PEM), e.g. Let's Encrypt fullchain.pem")
	keyFile := flag.String("key", "", "TLS private key file (PEM), e.g. Let's Encrypt privkey.pem")
	maxClipS := flag.String("max-clip", "32M", "maximum size of one clip (K/M/G suffix allowed)")
	var maxMemory int64
	flag.Func("max-memory", "maximum resident clip bytes (defaults to -max-total)", func(value string) error {
		var err error
		maxMemory, err = parseSize(value)
		return err
	})
	maxTotalS := flag.String("max-total", "512M", "maximum combined clip bytes in memory and on disk, oldest uploads evicted first")
	dir := flag.String("offload-dir", "", "directory for temporary storage, required if -max-memory < -max-total")
	maxEntries := flag.Int("max-entries", 10000, "maximum number of clips (1-100000, allow about 1 KiB of bookkeeping per clip)")
	maxAge := flag.Duration("max-age", 0, "expire clips after upload (e.g. 24h, 0 disables expiration)")
	showVersion := flag.Bool("version", false, "print version and exit")
	flag.Usage = func() {
		fmt.Fprintf(flag.CommandLine.Output(), "Usage: %s [options]\n\nAt least one of -http and -https is required.\n\nOptions:\n", os.Args[0])
		flag.PrintDefaults()
	}
	flag.Parse()

	if *showVersion {
		fmt.Println("net-clipboard-server", version)
		return
	}
	fail := func(format string, a ...any) {
		fmt.Fprintf(os.Stderr, "error: "+format+"\n", a...)
		os.Exit(2)
	}
	if flag.NArg() > 0 {
		fail("unexpected argument %q", flag.Arg(0))
	}
	if *httpAddr == "" && *httpsAddr == "" {
		fail("at least one of -http and -https is required")
	}
	if *httpsAddr != "" && (*certFile == "" || *keyFile == "") {
		fail("-https needs -cert and -key")
	}
	if *httpsAddr == "" && (*certFile != "" || *keyFile != "") {
		fail("-cert and -key are only used with -https")
	}
	maxClip, err := parseSize(*maxClipS)
	if err != nil {
		fail("-max-clip: %v", err)
	}
	maxTotal, err := parseSize(*maxTotalS)
	if err != nil {
		fail("-max-total: %v", err)
	}
	if maxMemory == 0 {
		maxMemory = maxTotal
	}
	l := limits{maxClip: maxClip, maxMemory: maxMemory, maxTotal: maxTotal, maxEntries: *maxEntries, maxAge: *maxAge}
	if err := l.validate(*dir); err != nil {
		fail("%v", err)
	}
	var file *os.File
	if *dir != "" {
		file, err = openOffload(*dir)
		if err != nil {
			fail("-offload-dir: %v", err)
		}
	}
	l.logLimits()
	store := NewStore(l, file)
	if *maxAge > 0 {
		go func() {
			for range time.Tick(time.Minute) {
				store.Expire()
			}
		}()
	}
	handler := logRequests(NewHandler(store))
	errc := make(chan error, 2)
	if *httpAddr != "" {
		srv := newServer(*httpAddr, handler)
		log.Printf("listening for HTTP on %s", *httpAddr)
		go func() { errc <- srv.ListenAndServe() }()
	}
	if *httpsAddr != "" {
		srv := newServer(*httpsAddr, handler)
		log.Printf("listening for HTTPS on %s (cert %s, key %s)", *httpsAddr, *certFile, *keyFile)
		go func() { errc <- srv.ListenAndServeTLS(*certFile, *keyFile) }()
	}
	log.Fatal(<-errc)
}
