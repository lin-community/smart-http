package main

import (
	"bytes"
	"fmt"
	"net"
	"os"
)

const singleResp = "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 13\r\nConnection: keep-alive\r\n\r\nHello, World!"
const maxBatch = 64

var respTable [maxBatch + 1][]byte

func init() {
	b := []byte(singleResp)
	for k := 1; k <= maxBatch; k++ {
		respTable[k] = bytes.Repeat(b, k)
	}
}

func handleConn(conn net.Conn) {
	defer conn.Close()
	if tc, ok := conn.(*net.TCPConn); ok {
		_ = tc.SetNoDelay(true)
	}
	buf := make([]byte, 16384)
	rlen := 0
	for {
		if rlen >= len(buf) {
			return
		}
		n, err := conn.Read(buf[rlen:])
		if n > 0 {
			rlen += n
			count := 0
			pos := 0
			for pos+3 < rlen && count < maxBatch {
				b0 := buf[pos]
				if b0 != 'G' && b0 != 'H' && b0 != 'P' {
					return
				}
				found := false
				for j := pos + 4; j+3 < rlen; j++ {
					if buf[j] == '\r' && buf[j+1] == '\n' && buf[j+2] == '\r' && buf[j+3] == '\n' {
						pos = j + 4
						count++
						found = true
						break
					}
				}
				if !found {
					break
				}
			}
			if pos > 0 {
				rem := rlen - pos
				if rem > 0 {
					copy(buf, buf[pos:rlen])
				}
				rlen = rem
			}
			if count > 0 {
				out := respTable[count]
				off := 0
				for off < len(out) {
					wn, werr := conn.Write(out[off:])
					if wn > 0 {
						off += wn
					}
					if werr != nil {
						return
					}
				}
			}
		}
		if err != nil {
			return
		}
	}
}

func main() {
	port := os.Getenv("PORT")
	if port == "" {
		port = "18086"
	}
	ln, err := net.Listen("tcp", "127.0.0.1:"+port)
	if err != nil {
		panic(err)
	}
	fmt.Printf("go_raw_http listening on 127.0.0.1:%s\n", port)
	for {
		c, err := ln.Accept()
		if err != nil {
			return
		}
		go handleConn(c)
	}
}
