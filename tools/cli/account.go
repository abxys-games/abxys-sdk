package main

// gw login、gw logout：把这台电脑绑定到 ABXYS 账号，和掌机的绑定是同一套（docs/device-api.md 的“绑定”）。
// 令牌只给这台电脑用；AI 运行这些命令也拿不到账号的邮箱和验证码（docs/creators.md 的“做游戏”频道）。

import (
	"bytes"
	"context"
	"crypto/rand"
	"crypto/sha256"
	"encoding/base64"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"time"
)

// siteURLs 是 ABXYS 的地址：第二个是香港的入口，内容相同，在大陆比直连快（按先答应的用，见 siteFor）。
var siteURLs = []string{"https://abxys.com", "https://hk.abxys.com:8443"}

// updateGW 是更新 gw 的办法：安装脚本再运行一次。
const updateGW = "update gw with 'curl -fsSL https://abxys.com/download/gw.sh | sh'"

type siteClient struct {
	server string
	token  string
	http   *http.Client
}

// siteFor 是给 server 的客户端；server 为空时用 siteURLs 里先答应的那个，晚 400 毫秒才试第二个。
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
			if resp.StatusCode != http.StatusUnauthorized { // 没带令牌，服务应当答 401；别的是中间的什么东西答的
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
	c.server = siteURLs[0] // 都连不上：后面的请求会说明原因
	return c
}

// do 发一个请求，把 JSON 的响应读进 out。返回的错误只表示没有连通；状态码由调用的人看。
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

// ---- 令牌 ----

// accountFile 是用户配置目录里 gw 的文件：device-token 是绑定好的令牌（见 tokenFile），login.json 是还没确认的绑定。
func accountFile(name string) (string, error) {
	dir, err := os.UserConfigDir()
	if err != nil {
		return "", err
	}
	return filepath.Join(dir, "gw", name), nil
}

// tokenFile 是存 server 这个服务发的令牌的文件名。ABXYS 的两个入口是同一个服务，共用 device-token；
// 别的地址（--server）各有各的文件。原因：令牌只发给发它的那个服务，--server 指到别处时带不走 ABXYS 的令牌。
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

// desktopDevice 是这台电脑的设备参数：高清的 RG34XX 那样的屏幕和按键，机型写 desktop。
func desktopDevice() map[string]any {
	return map[string]any{"model": "desktop", "player": "gwgo", "player_version": Version, "abi": fmt.Sprintf("%d.%d", abiMajor, abiMinor),
		"profiles": []string{"aarch64"}, "screen": []int{720, 480},
		"buttons": []string{"up", "down", "left", "right", "a", "b", "start", "select", "x", "y", "l1", "r1"}}
}

// ---- 登录 ----

// pendingLogin 是申请到、还没确认的绑定，存在 login.json 里：gw login 可以先返回，确认以后再运行一次。
type pendingLogin struct {
	Server   string    `json:"server"`
	Token    string    `json:"token"`
	Code     string    `json:"code"`
	URL      string    `json:"url"`
	Expires  time.Time `json:"expires"`
	Interval int       `json:"interval"`
}

type loginResult struct {
	Status    string `json:"status"` // logged_in 或 pending
	URL       string `json:"url,omitempty"`
	Code      string `json:"code,omitempty"`
	ExpiresIn int    `json:"expires_in,omitempty"` // 秒
}

const (
	loggedIn     = "logged_in"
	loginPending = "pending"
)

// bindStatus 问令牌绑定了没有：bound、pending，或者空（不认识、过期了）。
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

// startLogin 接着上次没确认、还没过期的绑定，没有时申请一个新的。
func (c *siteClient) startLogin() (*pendingLogin, *problem) {
	if path, err := accountFile("login.json"); err == nil {
		var l pendingLogin
		if raw, err := os.ReadFile(path); err == nil && json.Unmarshal(raw, &l) == nil && tokenFile(l.Server) == tokenFile(c.server) && time.Until(l.Expires) > 0 {
			return &l, nil
		}
	}
	raw := make([]byte, 32)
	if _, err := rand.Read(raw); err != nil {
		return nil, &problem{Code: "internal.random", Message: err.Error()}
	}
	l := &pendingLogin{Server: c.server, Token: "abxd_" + base64.RawURLEncoding.EncodeToString(raw)}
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
	l.Code, l.URL, l.Interval = r.Code, r.URL+"?c="+r.Code, max(r.Interval, 2)
	l.Expires = time.Now().Add(time.Duration(r.ExpiresIn) * time.Second)
	data, _ := json.Marshal(l)
	if err := writeAccountFile("login.json", data); err != nil {
		return nil, &problem{Code: "internal.io", Message: err.Error()}
	}
	return l, nil
}

// login 把这台电脑绑定到账号。wait 为真时说完地址一直等到确认；否则没确认就返回 pending，确认以后再调用一次。
func (c *siteClient) login(wait bool, say io.Writer) (*loginResult, *problem) {
	if c.token = readToken(c.server); c.token != "" {
		st, p := c.bindStatus()
		if p != nil {
			return nil, p
		}
		if st == "bound" {
			return &loginResult{Status: loggedIn}, nil
		}
		removeAccountFile(tokenFile(c.server)) // 在网站上解绑过
	}
	l, p := c.startLogin()
	if p != nil {
		return nil, p
	}
	c.token = l.Token
	if wait {
		fmt.Fprintf(say, "Open %s on your phone, sign in to ABXYS and confirm the code %s\n", l.URL, l.Code)
	}
	for {
		st, p := c.bindStatus()
		if p != nil && !wait {
			return nil, p
		}
		if st == "bound" {
			if err := writeAccountFile(tokenFile(c.server), []byte(l.Token)); err != nil {
				return nil, &problem{Code: "internal.io", Message: err.Error()}
			}
			removeAccountFile("login.json")
			if wait {
				fmt.Fprintln(say, "Bound.")
			}
			return &loginResult{Status: loggedIn}, nil
		}
		left := time.Until(l.Expires)
		if p == nil && st == "" || left <= 0 {
			removeAccountFile("login.json")
			return nil, &problem{Code: "account.code_expired", Message: "the code was not confirmed in time", Fix: "run 'gw login' for a new code"}
		}
		if !wait {
			return &loginResult{Status: loginPending, URL: l.URL, Code: l.Code, ExpiresIn: int(left.Seconds())}, nil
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
	if _, code, done := parseArgs(fs, "login", args, 0, stdout, stderr); done {
		return code
	}
	out := newOutput("login")
	// 不在终端里（AI 在运行）时不等确认：很多 AI 工具等命令结束才看得到输出，等着的话玩家看不到绑定码。
	res, p := siteFor(*server).login(!*jsonOut && isTerminal(stdout), stdout)
	if p != nil {
		out.fail(exitFailed, *p)
	} else {
		out.Result = res
	}
	return out.write(*jsonOut, stdout, stderr, func(w io.Writer) {
		if res != nil && res.Status == loggedIn {
			fmt.Fprintln(w, "This computer is logged in to ABXYS.")
		} else if res != nil {
			fmt.Fprintf(w, "Not logged in yet. Ask the player to open %s on a phone, sign in to ABXYS and confirm the code %s "+
				"(it works for %d more minutes).\nThen run 'gw login' again.\n", res.URL, res.Code, (res.ExpiresIn+59)/60)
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
			out.fail(exitFailed, offline(err)) // 令牌还有效，留着下次再解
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
