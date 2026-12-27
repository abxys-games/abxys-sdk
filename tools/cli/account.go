package main

// gw login and gw logout bind this computer to an ABXYS account, in the same way as a handheld is bound
// (docs/device-api.md).
// The token is only for this computer. AI that runs these commands never sees the email address of the account
// or its login code (docs/creators.md).

import (
	"bytes"
	"cmp"
	"context"
	"crypto/rand"
	"crypto/sha256"
	"encoding/base64"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"net/url"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"slices"
	"strings"
	"time"
)

// siteURLs are the addresses of ABXYS. The second one is an entry point in Hong Kong with the same content,
// faster than the first from mainland China (the first to answer is used, see siteFor).
var siteURLs = []string{"https://abxys.com", "https://hk.abxys.com:8443"}

// updateGW is how to update gw: run the install script again.
const updateGW = "update gw with 'curl -fsSL https://abxys.com/download/gw.sh | sh'"

type siteClient struct {
	server string
	token  string
	http   *http.Client
}

// siteFor returns a client for server. If server is empty it uses the address in siteURLs that answers first;
// the second one is tried 400 ms after the first.
func siteFor(server string) *siteClient {
	c := &siteClient{server: strings.TrimRight(server, "/"), http: &http.Client{Timeout: 30 * time.Second}}
	if server != "" {
		return c
	}
	ctx, cancel := context.WithTimeout(context.Background(), 15*time.Second)
	defer cancel()
	first := make(chan string, len(siteURLs))
	for i, u := range siteURLs {
		go func() {
			select {
			case <-ctx.Done():
				return
			case <-time.After(time.Duration(i) * 400 * time.Millisecond):
			}
			req, _ := http.NewRequestWithContext(ctx, "GET", u+"/api/device/bind", nil)
			resp, err := c.http.Do(req)
			if err != nil {
				first <- ""
				return
			}
			resp.Body.Close()
			if resp.StatusCode != http.StatusUnauthorized { // there is no token, so the service must answer 401; anything else came from something in between
				u = ""
			}
			first <- u
		}()
	}
	for range siteURLs {
		select {
		case c.server = <-first:
		case <-ctx.Done():
		}
		if c.server != "" {
			return c
		}
	}
	c.server = siteURLs[0] // neither can be reached: the next request will report why
	return c
}

// do sends a request and reads the JSON response into out. The returned error only means that there was no
// connection; the caller checks the status code.
func (c *siteClient) do(method, path string, body any, out any) (int, error) {
	var raw []byte
	kind := ""
	if body != nil {
		raw, _ = json.Marshal(body)
		kind = "application/json"
	}
	return c.send(method, path, kind, raw, out)
}

func (c *siteClient) send(method, path, kind string, body []byte, out any) (int, error) {
	req, err := http.NewRequest(method, c.server+path, bytes.NewReader(body))
	if err != nil {
		return 0, err
	}
	if kind != "" {
		req.Header.Set("Content-Type", kind)
	}
	if c.token != "" {
		req.Header.Set("Authorization", "Bearer "+c.token)
	}
	resp, err := c.http.Do(req)
	if err != nil {
		return 0, err
	}
	defer resp.Body.Close()
	raw, err := io.ReadAll(io.LimitReader(resp.Body, 1<<20))
	if err != nil {
		return 0, err
	}
	if out != nil && len(raw) > 0 {
		_ = json.Unmarshal(raw, out)
	}
	return resp.StatusCode, nil
}

func offline(err error) problem {
	return problem{Code: "account.offline", Message: "cannot reach ABXYS: " + err.Error(), Fix: "check the network and run the command again"}
}

func unexpected(what string, status int, code string) problem {
	return problem{Code: "account.server", Message: fmt.Sprintf("ABXYS did not accept %s (HTTP %d %s)", what, status, code),
		Fix: "wait a minute and run the command again; if it keeps failing, " + updateGW}
}

// ---- Tokens ----

// accountFile is a file of gw in the user's configuration directory: device-token is the bound token (see
// tokenFile), login.json is a binding that is not confirmed yet.
func accountFile(name string) (string, error) {
	dir, err := os.UserConfigDir()
	if err != nil {
		return "", err
	}
	return filepath.Join(dir, "gw", name), nil
}

// tokenFile is the name of the file that holds the token issued by the service at server. The two entry points
// of ABXYS are the same service and share device-token; every other address (--server) has a file of its own.
// Reason: a token is sent only to the service that issued it, so pointing --server elsewhere cannot take the
// ABXYS token along.
func tokenFile(server string) string {
	server = strings.TrimRight(server, "/")
	if server == "" || slices.Contains(siteURLs, server) {
		return "device-token"
	}
	sum := sha256.Sum256([]byte(server))
	return fmt.Sprintf("device-token-%x", sum[:6])
}

func readToken(server string) string {
	path, err := accountFile(tokenFile(server))
	if err != nil {
		return ""
	}
	raw, _ := os.ReadFile(path)
	return strings.TrimSpace(string(raw))
}

func writeAccountFile(name string, data []byte) error {
	path, err := accountFile(name)
	if err != nil {
		return err
	}
	if err := os.MkdirAll(filepath.Dir(path), 0o700); err != nil {
		return err
	}
	return os.WriteFile(path, data, 0o600)
}

func removeAccountFile(name string) {
	if path, err := accountFile(name); err == nil {
		os.Remove(path)
	}
}

// desktopDevice is the device description of this computer: the screen and buttons of an hd RG34XX, with
// desktop as the model.
func desktopDevice() map[string]any {
	// os is shown on the page where the player chooses Allow, so that they know which computer is asking.
	system := map[string]string{"darwin": "mac", "windows": "windows"}[runtime.GOOS]
	if system == "" {
		system = "linux"
		if inWSL() {
			system = "windows"
		}
	}
	return map[string]any{"model": "desktop", "os": system, "player": "gwgo", "player_version": Version, "abi": fmt.Sprintf("%d.%d", abiMajor, abiMinor),
		"profiles": []string{"aarch64"}, "screen": []int{720, 480},
		"buttons": []string{"up", "down", "left", "right", "a", "b", "start", "select", "x", "y", "l1", "r1"}}
}

// ---- Login ----

// pendingLogin is a binding that was requested but not confirmed yet, stored in login.json. This lets gw login
// return first and be run again after the confirmation.
type pendingLogin struct {
	Server   string    `json:"server"`
	Token    string    `json:"token"`
	URL      string    `json:"url"`
	Expires  time.Time `json:"expires"`
	Interval int       `json:"interval"`
	Opened   bool      `json:"opened,omitempty"` // the page was already opened in the browser: only once per link
}

type loginResult struct {
	Status    string `json:"status"`                // logged_in or pending
	Account   string `json:"account,omitempty"`     // logged in with a key: the public name of the account
	URL       string `json:"url,omitempty"`         // the page where the player chooses Allow
	Opened    bool   `json:"opened,omitempty"`      // gw opened it in the browser of this computer
	ExpiresIn int    `json:"expires_in,omitempty"`  // in seconds
	Tell      string `json:"tell_player,omitempty"` // the one thing to tell the player now
}

const (
	loggedIn     = "logged_in"
	loginPending = "pending"
)

// bindStatus asks whether the token is bound: bound, pending, or empty (unknown or expired).
func (c *siteClient) bindStatus() (string, *problem) {
	var r struct {
		Status string `json:"status"`
		Error  string `json:"error"`
	}
	st, err := c.do("GET", "/api/device/bind", nil, &r)
	switch {
	case err != nil:
		p := offline(err)
		return "", &p
	case st == http.StatusOK:
		return r.Status, nil
	case st == http.StatusUnauthorized || st == http.StatusGone:
		return "", nil
	}
	p := unexpected("the question whether this computer is bound", st, r.Error)
	return "", &p
}

func newToken() (string, *problem) {
	raw := make([]byte, 32)
	if _, err := rand.Read(raw); err != nil {
		return "", &problem{Code: "internal.random", Message: err.Error()}
	}
	return "abxd_" + base64.RawURLEncoding.EncodeToString(raw), nil
}

// loginWithKey logs in with a one-time key from the website: the player was signed in there when they copied the
// sentence for their AI, so there is nothing left to allow. The key decides the account, so a sentence that came
// from somebody else must not move this computer to their account: the player is asked first.
func (c *siteClient) loginWithKey(key string) (*loginResult, *problem) {
	if c.token = readToken(c.server); c.token == "" {
		var p *problem
		if c.token, p = newToken(); p != nil {
			return nil, p
		}
		// Saved before the key is used up: if the answer gets lost, the next run finds out that this token is bound.
		if err := writeAccountFile(tokenFile(c.server), []byte(c.token)); err != nil {
			return nil, &problem{Code: "internal.io", Message: err.Error()}
		}
	}
	var r struct {
		Status  string `json:"status"`
		Account string `json:"account"` // the public name of the account of the key
		Error   string `json:"error"`
	}
	st, err := c.do("POST", "/api/device/bind", map[string]any{"device": desktopDevice(), "key": key}, &r)
	switch {
	case err != nil:
		p := offline(err)
		return nil, &p
	case r.Status == "bound":
		removeAccountFile("login.json")
		return &loginResult{Status: loggedIn, Account: r.Account, Tell: "Connected to the ABXYS account " + r.Account + "."}, nil
	case r.Error == "already_bound":
		return nil, &problem{Code: "account.other_account", Message: "this computer is connected to another ABXYS account; the key is for " + r.Account,
			Fix: "ask the player: \"This computer is connected to another ABXYS account. Switch it to " + r.Account + "?\" If yes, run 'gw logout' and then this command again. If no, carry on without the key"}
	case r.Error == "bad_login_key":
		// The key may have done its work already: the answer got lost, or the AI read the instructions twice.
		st, p := c.bindStatus()
		if p != nil {
			return nil, p
		}
		if st == "bound" {
			return &loginResult{Status: loggedIn}, nil
		}
		removeAccountFile(tokenFile(c.server))
		return nil, &problem{Code: "account.key_used", Message: "this key was used already or is more than an hour old",
			Fix: "carry on without it; when 'gw preview' says that this computer is not logged in, run 'gw login'"}
	}
	p := unexpected("the login", st, r.Error)
	return nil, &p
}

// startLogin continues the last binding that is not confirmed and has not expired, or requests a new one.
func (c *siteClient) startLogin() (*pendingLogin, *problem) {
	if path, err := accountFile("login.json"); err == nil {
		var l pendingLogin
		if raw, err := os.ReadFile(path); err == nil && json.Unmarshal(raw, &l) == nil && tokenFile(l.Server) == tokenFile(c.server) && time.Until(l.Expires) > 0 {
			return &l, nil
		}
	}
	token, p := newToken()
	if p != nil {
		return nil, p
	}
	l := &pendingLogin{Server: c.server, Token: token}
	c.token = l.Token
	var r struct {
		Code      string `json:"code"`
		URL       string `json:"url"`
		ExpiresIn int    `json:"expires_in"`
		Interval  int    `json:"interval"`
		Error     string `json:"error"`
	}
	st, err := c.do("POST", "/api/device/bind", map[string]any{"device": desktopDevice()}, &r)
	if err != nil {
		p := offline(err)
		return nil, &p
	}
	if st/100 != 2 || r.Code == "" {
		p := unexpected("the login", st, r.Error)
		return nil, &p
	}
	l.URL, l.Interval = r.URL+"?c="+r.Code, max(r.Interval, 2)
	l.Expires = time.Now().Add(time.Duration(r.ExpiresIn) * time.Second)
	if p := l.save(); p != nil {
		return nil, p
	}
	return l, nil
}

func (l *pendingLogin) save() *problem {
	data, _ := json.Marshal(l)
	if err := writeAccountFile("login.json", data); err != nil {
		return &problem{Code: "internal.io", Message: err.Error()}
	}
	return nil
}

// openBrowser opens a page in the browser of this computer and reports whether that worked. It does nothing in
// an SSH session (the browser would open on the other computer) or on Linux without a desktop. Tests replace it.
var openBrowser = func(page string) bool {
	u, err := url.Parse(page)
	if err != nil || u.Scheme != "https" && u.Scheme != "http" || u.Host == "" || os.Getenv("SSH_CONNECTION") != "" {
		return false
	}
	var cmd *exec.Cmd
	switch {
	case runtime.GOOS == "darwin":
		cmd = exec.Command("open", u.String())
	case inWSL(): // WSL: the browser of Windows
		cmd = exec.Command("rundll32.exe", "url.dll,FileProtocolHandler", u.String())
	case os.Getenv("DISPLAY") != "" || os.Getenv("WAYLAND_DISPLAY") != "":
		// In a session of its own: AI tools that cut off a command kill its whole process group, and a browser
		// that was started for this page would go with it.
		cmd = exec.Command("setsid", "xdg-open", u.String())
	default:
		return false
	}
	if cmd.Start() != nil {
		return false
	}
	done := make(chan error, 1)
	go func() { done <- cmd.Wait() }()
	select {
	case err := <-done:
		return err == nil
	case <-time.After(5 * time.Second): // some openers keep running as long as the browser does
		return true
	}
}

// inWSL reports whether gw runs in the Linux of Windows (WSL).
func inWSL() bool {
	version, _ := os.ReadFile("/proc/version")
	return strings.Contains(strings.ToLower(string(version)), "microsoft")
}

// loginWait is how long gw login waits for the player outside a terminal after it opened the page. It must stay
// below the time limits that AI tools set for a command.
var loginWait = 60 * time.Second

// login binds this computer to an account: it opens a page in the browser where the player chooses Allow. In a
// terminal it waits until the link expires. Otherwise it waits for loginWait if the page is open, returns pending
// if there is no answer yet, and is called again afterwards.
func (c *siteClient) login(terminal bool, say io.Writer) (*loginResult, *problem) {
	if c.token = readToken(c.server); c.token != "" {
		st, p := c.bindStatus()
		if p != nil {
			return nil, p
		}
		if st == "bound" {
			return &loginResult{Status: loggedIn}, nil
		}
		removeAccountFile(tokenFile(c.server)) // it was unbound on the website
	}
	l, p := c.startLogin()
	if p != nil {
		return nil, p
	}
	c.token = l.Token
	// Ask before opening the page: the player may have answered since the last run.
	st, p := c.bindStatus()
	if p == nil && st == "pending" && !l.Opened && openBrowser(l.URL) {
		l.Opened = true
		_ = l.save()
	}
	if l.Opened { // also outside a terminal: if the command is cut off while it waits, this line still has the address
		fmt.Fprintf(say, "Choose Allow on the page that opened in the browser. If it isn't there, open %s\n", l.URL)
	} else if terminal {
		fmt.Fprintf(say, "Open %s in a browser and choose Allow\n", l.URL)
	}
	until := time.Now()
	if l.Opened {
		until = until.Add(loginWait)
	}
	answered := false
	for ; ; st, p = c.bindStatus() {
		answered = answered || p == nil
		if st == "bound" {
			if err := writeAccountFile(tokenFile(c.server), []byte(l.Token)); err != nil {
				return nil, &problem{Code: "internal.io", Message: err.Error()}
			}
			removeAccountFile("login.json")
			return &loginResult{Status: loggedIn}, nil
		}
		left := time.Until(l.Expires)
		if p == nil && st == "" || left <= 0 {
			removeAccountFile("login.json")
			return nil, &problem{Code: "account.code_expired", Message: "nobody chose Allow in time", Fix: "run 'gw login' again; it opens a new page"}
		}
		if !terminal && time.Now().After(until) {
			if !answered { // one failed question is no reason to stop waiting, but nothing worked at all
				return nil, p
			}
			return &loginResult{Status: loginPending, URL: l.URL, Opened: l.Opened, ExpiresIn: int(left.Seconds()),
				Tell: "Open " + l.URL + " in the browser where you use ABXYS and choose Allow."}, nil
		}
		time.Sleep(time.Duration(l.Interval) * time.Second)
	}
}

func isTerminal(w io.Writer) bool {
	f, ok := w.(*os.File)
	if !ok {
		return false
	}
	st, err := f.Stat()
	return err == nil && st.Mode()&os.ModeCharDevice != 0
}

func cmdLogin(args []string, stdout, stderr io.Writer) int {
	fs, jsonOut := newFlagSet("login")
	server := fs.String("server", "", "the ABXYS server (default "+siteURLs[0]+")")
	key := fs.String("key", "", "a one-time key from the website: log in without opening a page")
	if _, code, done := parseArgs(fs, "login", args, 0, stdout, stderr); done {
		return code
	}
	out := newOutput("login")
	// Outside a terminal (AI is running the command) do not wait long: many AI tools show the output only after a
	// command ends, so a player whose browser did not open would never see the address.
	terminal, say := !*jsonOut && isTerminal(stdout), stderr
	if terminal {
		say = stdout
	}
	var res *loginResult
	var p *problem
	if *key != "" {
		res, p = siteFor(*server).loginWithKey(*key)
	} else {
		res, p = siteFor(*server).login(terminal, say)
	}
	if p != nil {
		out.fail(exitFailed, *p)
	} else {
		out.Result = res
	}
	return out.write(*jsonOut, stdout, stderr, func(w io.Writer) {
		if res != nil && res.Status == loggedIn {
			fmt.Fprintln(w, cmp.Or(res.Tell, "This computer is logged in to ABXYS."))
		} else if res != nil {
			fmt.Fprintf(w, "%s\nThen run 'gw login' again.\n", res.Tell)
		}
	})
}

func cmdLogout(args []string, stdout, stderr io.Writer) int {
	fs, jsonOut := newFlagSet("logout")
	server := fs.String("server", "", "the ABXYS server (default "+siteURLs[0]+")")
	if _, code, done := parseArgs(fs, "logout", args, 0, stdout, stderr); done {
		return code
	}
	out := newOutput("logout")
	removeAccountFile("login.json")
	if token := readToken(*server); token != "" {
		c := siteFor(*server)
		c.token = token
		st, err := c.do("DELETE", "/api/device/bind", nil, nil)
		switch {
		case err != nil:
			out.fail(exitFailed, offline(err)) // the token is still valid, keep it to unbind later
		case st/100 != 2 && st != http.StatusUnauthorized:
			out.fail(exitFailed, unexpected("the logout", st, ""))
		default:
			removeAccountFile(tokenFile(*server))
		}
	}
	return out.write(*jsonOut, stdout, stderr, func(w io.Writer) {
		if out.OK {
			fmt.Fprintln(w, "This computer is logged out of ABXYS.")
		}
	})
}
