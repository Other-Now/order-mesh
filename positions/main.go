// positions: per-account positions and P&L, built from the matcher's fill feed.
//
// It subscribes over TCP with the last fill sequence number it has applied and receives every fill
// after it. Fills are applied strictly in sequence: seq <= last is a resend and is skipped, seq >
// last+1 is a gap (counted; never expected). That makes the feed exactly-once across matcher and
// positions restarts: a restarted matcher rebuilds identical fill numbers from its journal, and a
// restarted positions service simply resubscribes from 0.
//
// Invariants exposed for reconciliation (/summary): every trade has a buyer and a seller at one
// price, so across all accounts net quantity per symbol is 0 and cash sums to 0; the fill digest
// (order-independent sum of a per-fill hash, same function as the C++ matcher) must equal the
// matcher's when both have the same fill count.
//
// HTTP:  /metrics (Prometheus)  /summary (JSON)  /positions?account=N (JSON)
package main

import (
	"bufio"
	"encoding/binary"
	"encoding/json"
	"flag"
	"fmt"
	"io"
	"log"
	"net"
	"net/http"
	"sort"
	"strconv"
	"sync"
	"time"

	"github.com/prometheus/client_golang/prometheus"
	"github.com/prometheus/client_golang/prometheus/promauto"
	"github.com/prometheus/client_golang/prometheus/promhttp"
)

// Fill mirrors the 64-byte C++ struct om::Fill (little-endian, packed as declared).
type Fill struct {
	Seq, TradeID, OrdKey uint64
	Symbol, Account      uint32
	Price                int64
	Qty                  uint32
	Side, Aggressor      uint8
	Pad                  uint16
	TMatch, FromSeq      uint64
}

const fillSize = 64

func decode(b []byte) Fill {
	le := binary.LittleEndian
	return Fill{
		Seq: le.Uint64(b[0:]), TradeID: le.Uint64(b[8:]), OrdKey: le.Uint64(b[16:]),
		Symbol: le.Uint32(b[24:]), Account: le.Uint32(b[28:]), Price: int64(le.Uint64(b[32:])),
		Qty: le.Uint32(b[40:]), Side: b[44], Aggressor: b[45], TMatch: le.Uint64(b[48:]),
	}
}

func mix(x uint64) uint64 { // splitmix64 finalizer, identical to the C++ side
	x += 0x9E3779B97F4A7C15
	x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9
	x = (x ^ (x >> 27)) * 0x94D049BB133111EB
	return x ^ (x >> 31)
}

func digestTerm(f Fill) uint64 {
	return mix(f.Seq ^ mix(uint64(f.Account)^(uint64(f.Symbol)<<32)) ^ mix(uint64(f.Price)^(uint64(f.Qty)<<40)^uint64(f.Side)))
}

type key struct{ acct, sym uint32 }
type pos struct {
	Qty  int64 // net shares
	Cash int64 // ticks; buys negative
}

type Book struct {
	mu      sync.Mutex
	pos     map[key]*pos
	lastPx  map[uint32]int64
	lastSeq uint64
	fills   uint64
	digest  uint64
	skipped uint64 // resends (seq <= last)
	gaps    uint64 // seq > last+1: must stay 0
}

func (b *Book) apply(f Fill) {
	b.mu.Lock()
	defer b.mu.Unlock()
	if f.Seq <= b.lastSeq {
		b.skipped++
		return
	}
	if f.Seq != b.lastSeq+1 {
		b.gaps++
	}
	b.lastSeq = f.Seq
	b.fills++
	b.digest += digestTerm(f)
	k := key{f.Account, f.Symbol}
	p := b.pos[k]
	if p == nil {
		p = &pos{}
		b.pos[k] = p
	}
	n := int64(f.Qty)
	if f.Side == 0 { // buy
		p.Qty += n
		p.Cash -= n * f.Price
	} else {
		p.Qty -= n
		p.Cash += n * f.Price
	}
	b.lastPx[f.Symbol] = f.Price
}

type Summary struct {
	Fills      uint64 `json:"fills"`
	LastSeq    uint64 `json:"last_seq"`
	Digest     string `json:"fill_digest"`
	Skipped    uint64 `json:"resends_skipped"`
	Gaps       uint64 `json:"gaps"`
	Accounts   int    `json:"accounts"`
	NetQtySum  int64  `json:"net_qty_sum_abs"` // sum over symbols of |sum of qty over accounts|: must be 0
	CashSum    int64  `json:"cash_sum"`        // must be 0
	Reconnects uint64 `json:"reconnects"`
}

func (b *Book) summary(reconnects uint64) Summary {
	b.mu.Lock()
	defer b.mu.Unlock()
	perSym := map[uint32]int64{}
	accts := map[uint32]bool{}
	var cash int64
	for k, p := range b.pos {
		perSym[k.sym] += p.Qty
		cash += p.Cash
		accts[k.acct] = true
	}
	var net int64
	for _, q := range perSym {
		if q < 0 {
			q = -q
		}
		net += q
	}
	return Summary{b.fills, b.lastSeq, fmt.Sprintf("%016x", b.digest), b.skipped, b.gaps, len(accts), net, cash, reconnects}
}

type AcctPos struct {
	Symbol uint32  `json:"symbol"`
	Qty    int64   `json:"qty"`
	Cash   float64 `json:"cash"`
	PnL    float64 `json:"pnl_mtm"` // cash + qty * last trade price
}

func (b *Book) account(a uint32) []AcctPos {
	b.mu.Lock()
	defer b.mu.Unlock()
	var out []AcctPos
	for k, p := range b.pos {
		if k.acct != a {
			continue
		}
		mtm := p.Cash + p.Qty*b.lastPx[k.sym]
		out = append(out, AcctPos{k.sym, p.Qty, float64(p.Cash) / 100, float64(mtm) / 100})
	}
	sort.Slice(out, func(i, j int) bool { return out[i].Symbol < out[j].Symbol })
	return out
}

func main() {
	src := flag.String("fills", "127.0.0.1:7401", "matcher fill feed host:port")
	httpAddr := flag.String("http", ":9601", "HTTP listen address (/metrics, /summary, /positions)")
	flag.Parse()

	b := &Book{pos: map[key]*pos{}, lastPx: map[uint32]int64{}}
	var reconnects uint64

	promauto.NewGaugeFunc(prometheus.GaugeOpts{Name: "om_positions_fills_applied"}, func() float64 { b.mu.Lock(); defer b.mu.Unlock(); return float64(b.fills) })
	promauto.NewGaugeFunc(prometheus.GaugeOpts{Name: "om_positions_last_seq"}, func() float64 { b.mu.Lock(); defer b.mu.Unlock(); return float64(b.lastSeq) })
	promauto.NewGaugeFunc(prometheus.GaugeOpts{Name: "om_positions_resends_skipped"}, func() float64 { b.mu.Lock(); defer b.mu.Unlock(); return float64(b.skipped) })
	promauto.NewGaugeFunc(prometheus.GaugeOpts{Name: "om_positions_gaps"}, func() float64 { b.mu.Lock(); defer b.mu.Unlock(); return float64(b.gaps) })
	promauto.NewGaugeFunc(prometheus.GaugeOpts{Name: "om_positions_feed_reconnects"}, func() float64 { b.mu.Lock(); defer b.mu.Unlock(); return float64(reconnects) })

	http.Handle("/metrics", promhttp.Handler())
	http.HandleFunc("/summary", func(w http.ResponseWriter, _ *http.Request) {
		b.mu.Lock()
		r := reconnects
		b.mu.Unlock()
		json.NewEncoder(w).Encode(b.summary(r))
	})
	http.HandleFunc("/positions", func(w http.ResponseWriter, r *http.Request) {
		a, err := strconv.ParseUint(r.URL.Query().Get("account"), 10, 32)
		if err != nil {
			http.Error(w, "account=N required", 400)
			return
		}
		json.NewEncoder(w).Encode(b.account(uint32(a)))
	})
	go func() { log.Fatal(http.ListenAndServe(*httpAddr, nil)) }()

	for first := true; ; first = false {
		c, err := net.Dial("tcp", *src)
		if err != nil {
			time.Sleep(100 * time.Millisecond)
			continue
		}
		b.mu.Lock()
		from := b.lastSeq
		if !first {
			reconnects++
		}
		b.mu.Unlock()
		req := make([]byte, fillSize)
		binary.LittleEndian.PutUint64(req[56:], from)
		if _, err := c.Write(req); err != nil {
			c.Close()
			continue
		}
		log.Printf("subscribed to %s from seq %d", *src, from)
		r := bufio.NewReaderSize(c, 1<<16)
		buf := make([]byte, fillSize)
		for {
			if _, err := io.ReadFull(r, buf); err != nil {
				log.Printf("fill feed down: %v (applied %d, last seq %d)", err, b.fills, b.lastSeq)
				break
			}
			b.apply(decode(buf))
		}
		c.Close()
		time.Sleep(50 * time.Millisecond)
	}
}
