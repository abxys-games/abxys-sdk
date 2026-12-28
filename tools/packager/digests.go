package packager

import (
	"bytes"
	"crypto/sha256"
	"encoding/binary"
	"encoding/hex"
	"errors"
	"fmt"
	"hash/crc32"
	"slices"
)

// Packages with a digests section (the rules are in docs/game-package.md, the layout in gwp_digests in gwp.h).
// The head of such a package is the header, the section directory and the digests section. The signature covers
// the head, and the digests in it cover every other byte up to the signature section. So a handheld can start
// a large game without reading the whole file.
const (
	// SectionDigests is always the first section.
	SectionDigests = 13
	// DigestBlock is the only block size there is.
	DigestBlock = 64 << 10
	// DigestsABIMinor: a package with digests asks for at least ABI 2.18, so that older systems refuse it.
	DigestsABIMinor = 18
	// MaxDigestsPackage is the largest package with digests.
	MaxDigestsPackage = 1 << 30

	digestsHeader    = 32
	digestsTailAlign = 512
	digestsMessage   = "abxys-package\n"
)

func alignUp(v, to int) int { return (v + to - 1) / to * to }

// HasDigests tells whether a package has a digests section, from its first bytes. Such a package is only
// checked by the rules here, never by the signature over the whole file.
func HasDigests(data []byte) bool {
	le := binary.LittleEndian
	return len(data) >= HeaderSize+SectionSize && le.Uint32(data) == Magic && le.Uint32(data[136:]) == HeaderSize &&
		le.Uint32(data[132:]) > 0 && le.Uint32(data[HeaderSize:]) == SectionDigests
}

// WriteDigests builds a package with a digests section. The last of the sections must be the signature
// section; the digests section is added.
func WriteDigests(h Header, sections []Section) ([]byte, error) {
	if h.ABIMajor < 2 || h.ABIMajor == 2 && h.ABIMinor < DigestsABIMinor {
		return nil, fmt.Errorf("a package with digests must ask for ABI 2.%d or later, not %d.%d", DigestsABIMinor, h.ABIMajor, h.ABIMinor)
	}
	n := len(sections)
	if n == 0 || sections[n-1].Type != SectionSignature || len(sections[n-1].Data) != SignatureSize {
		return nil, errors.New("the last section must be the signature section")
	}
	// Small sections go before the assets: a handheld checks their blocks before it starts the game.
	isAssets := func(s Section) int {
		if s.Type == SectionAssets || s.Type == SectionAssetsClassic {
			return 1
		}
		return 0
	}
	sections = slices.Clone(sections)
	slices.SortStableFunc(sections[:n-1], func(a, b Section) int { return isAssets(a) - isAssets(b) })
	// The number of blocks depends on where the signature section is, which depends on the size of the
	// digests section: grow it until both fit.
	dir := alignUp(HeaderSize+SectionSize*(n+1), SectionAlign)
	blocks, tail := 0, 0
	for {
		end := dir + digestsHeader + blocks*sha256.Size
		for _, s := range sections[:n-1] {
			end = alignUp(end, SectionAlign) + len(s.Data)
		}
		tail = alignUp(end, digestsTailAlign)
		if want := alignUp(tail, DigestBlock) / DigestBlock; want > blocks {
			blocks = want
			continue
		}
		break
	}
	if tail+SignatureSize > MaxDigestsPackage {
		return nil, fmt.Errorf("the package is larger than %d bytes", MaxDigestsPackage)
	}
	le := binary.LittleEndian
	table := make([]byte, digestsHeader+blocks*sha256.Size)
	le.PutUint32(table, DigestBlock)
	le.PutUint32(table[4:], uint32(blocks))
	all := append([]Section{{Type: SectionDigests, Data: table}}, sections[:n-1]...)
	// Write puts the sections one after the other; the signature section is then moved up to tail.
	out, err := Write(h, append(all, sections[n-1]))
	if err != nil {
		return nil, err
	}
	entry := HeaderSize + SectionSize*n
	at := int(le.Uint32(out[entry+8:]))
	if at > tail {
		return nil, errors.New("internal error: the signature section is misplaced")
	}
	sig := append([]byte(nil), out[at:]...)
	out = append(append(out[:at], make([]byte, tail-at)...), sig...)
	le.PutUint32(out[entry+8:], uint32(tail))
	le.PutUint32(out[entry+16:], 0)
	head := dir + len(table)
	for k := 0; k < blocks; k++ {
		if from, to := digestRange(k, head, tail); from < to {
			sum := sha256.Sum256(out[from:to])
			copy(out[dir+digestsHeader+k*sha256.Size:], sum[:])
		}
	}
	le.PutUint32(out[HeaderSize+16:], crc32.ChecksumIEEE(out[dir:head]))
	return out, nil
}

// digestRange is the part of the file that the digest of block k covers; it is empty when the whole block is in
// the head.
func digestRange(k, head, tail int) (from, to int) {
	from, to = max(k*DigestBlock, head), min((k+1)*DigestBlock, tail)
	return min(from, to), to
}

// digestsLayout is a head that follows the rules.
type digestsLayout struct{ dir, head, tail, blocks int }

// readDigests checks everything about a package with digests except the digests themselves and the signature.
func readDigests(data []byte) (l digestsLayout, err error) {
	le := binary.LittleEndian
	bad := func(format string, args ...any) (digestsLayout, error) { return l, fmt.Errorf(format, args...) }
	if !HasDigests(data) {
		return bad("the package has no digests section")
	}
	if len(data) > MaxDigestsPackage {
		return bad("the package is larger than %d bytes", MaxDigestsPackage)
	}
	if major, minor := le.Uint16(data[8:]), le.Uint16(data[10:]); major < 2 || major == 2 && minor < DigestsABIMinor {
		return bad("a package with digests must ask for ABI 2.%d or later, not %d.%d", DigestsABIMinor, major, minor)
	}
	count := int(le.Uint32(data[132:]))
	if count < 2 || count > 64 || HeaderSize+count*SectionSize > len(data) {
		return bad("section directory is damaged")
	}
	entry := func(i int) (typ, profile uint32, off, size int, crc uint32) {
		d := data[HeaderSize+i*SectionSize:]
		return le.Uint32(d), le.Uint32(d[4:]), int(le.Uint32(d[8:])), int(le.Uint32(d[12:])), le.Uint32(d[16:])
	}
	_, profile, off, size, _ := entry(0)
	l.dir = alignUp(HeaderSize+count*SectionSize, SectionAlign)
	if profile != ProfileAny || off != l.dir || size < digestsHeader || off+size > len(data) {
		return bad("the digests section is in the wrong place")
	}
	l.head = off + size
	typ, _, off, size, crc := entry(count - 1)
	if typ != SectionSignature || size != SignatureSize || off+size != len(data) || crc != 0 || off%digestsTailAlign != 0 || off < l.head {
		return bad("the signature section is in the wrong place")
	}
	l.tail, l.blocks = off, alignUp(off, DigestBlock)/DigestBlock
	table := data[l.dir:l.head]
	if le.Uint32(table) != DigestBlock || int(le.Uint32(table[4:])) != l.blocks || len(table) != digestsHeader+l.blocks*sha256.Size {
		return bad("the digests do not cover the package")
	}
	if !zeros(table[8:digestsHeader]) {
		return bad("the digests section is damaged")
	}
	for i := 1; i < count-1; i++ {
		typ, _, off, size, _ := entry(i)
		if typ == SectionDigests || typ == SectionSignature || off < l.head || off+size > l.tail {
			return bad("section %d is in the wrong place", i)
		}
		for k := 1; k < i; k++ {
			if _, _, o, s, _ := entry(k); size != 0 && s != 0 && off < o+s && o < off+size {
				return bad("sections %d and %d overlap", k, i)
			}
		}
	}
	for k := 0; k < l.blocks && (k+1)*DigestBlock <= l.head; k++ {
		if !zeros(l.digest(data, k)) {
			return bad("the digests section is damaged")
		}
	}
	if a := le.Uint32(data[l.tail:]); a != SigNone && a != SigECDSAP256 {
		return bad("unknown signature algorithm %d", a)
	}
	if !zeros(data[l.tail+72:]) {
		return bad("the signature section is damaged")
	}
	return l, nil
}

func (l digestsLayout) digest(data []byte, k int) []byte {
	at := l.dir + digestsHeader + k*sha256.Size
	return data[at : at+sha256.Size]
}

func zeros(b []byte) bool { return len(bytes.Trim(b, "\x00")) == 0 }

// CheckDigests checks a package with digests by all the rules except the signature, and every block. It returns
// the offsets in the file of the blocks that do not match.
func CheckDigests(data []byte) (bad []int, err error) {
	l, err := readDigests(data)
	if err != nil {
		return nil, err
	}
	for k := 0; k < l.blocks; k++ {
		if from, to := digestRange(k, l.head, l.tail); from < to {
			if sum := sha256.Sum256(data[from:to]); !bytes.Equal(sum[:], l.digest(data, k)) {
				bad = append(bad, k*DigestBlock)
			}
		}
	}
	return bad, nil
}

// ListSHA256 is what the list of ABXYS has as the sha256 of a package, which is also what a handheld sends to
// find an opponent online. For a package with digests it is the content digest: the SHA-256 of the signed
// message, which does not change when only the signature does. For other packages it is the SHA-256 of the file.
func ListSHA256(data []byte) (string, error) {
	if !HasDigests(data) {
		sum := sha256.Sum256(data)
		return hex.EncodeToString(sum[:]), nil
	}
	l, err := readDigests(data)
	if err != nil {
		return "", err
	}
	sum := contentDigest(data, l)
	return hex.EncodeToString(sum[:]), nil
}

// SplitDigests returns the two parts of a package with digests that ABXYS takes separately: the head, and the
// file up to the signature section. It checks all the rules except the digests themselves and the signature.
func SplitDigests(data []byte) (head, body []byte, err error) {
	l, err := readDigests(data)
	if err != nil {
		return nil, nil, err
	}
	return data[:l.head], data[:l.tail], nil
}

func contentDigest(data []byte, l digestsLayout) [32]byte {
	return sha256.Sum256(append([]byte(digestsMessage), data[:l.head]...))
}
