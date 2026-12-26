// Command net-clipboard-server stores one encrypted clip per ID in memory and
// serves it over HTTP and/or HTTPS. See README.md and docs/protocol.md.
package main

import (
	"flag"
	"fmt"
	"log"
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
	if err != nil || n <= 0 {
		return 0, fmt.Errorf("invalid size %q", s)
	}
	return n * mult, nil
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
	httpAddr := flag.String("http", "", "listen address for plain HTTP, e.g. :8080 (empty: disabled)")
	httpsAddr := flag.String("https", "", "listen address for HTTPS, e.g. :443 (empty: disabled; needs -cert and -key)")
	certFile := flag.String("cert", "", "TLS certificate chain file (PEM), e.g. Let's Encrypt fullchain.pem")
	keyFile := flag.String("key", "", "TLS private key file (PEM), e.g. Let's Encrypt privkey.pem")
	maxClipS := flag.String("max-clip", "32M", "maximum size of one clip (K/M/G suffix allowed)")
	maxTotalS := flag.String("max-total", "512M", "maximum total size of all clips; least recently used clips are evicted")
	maxEntries := flag.Int("max-entries", 10000, "maximum number of clips; least recently used clips are evicted")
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
	if maxTotal < maxClip {
		fail("-max-total must be at least -max-clip")
	}
	if *maxEntries < 1 {
		fail("-max-entries must be at least 1")
	}

	if *maxAge < 0 {
		fail("-max-age must be nonnegative")
	}
	store := NewStore(maxClip, maxTotal, *maxEntries, *maxAge)
	if *maxAge > 0 {
		go func() {
			for range time.Tick(time.Minute) {
				store.Expire()
			}
		}()
	}
	handler := logRequests(NewHandler(store))
	log.Printf("net-clipboard-server %s: max-clip=%d max-total=%d max-entries=%d max-age=%s",
		version, maxClip, maxTotal, *maxEntries, *maxAge)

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
