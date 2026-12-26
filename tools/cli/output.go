package main

import (
	"encoding/json"
	"fmt"
	"io"
)

// output 是所有命令 --json 输出的外层结构。result 的内容由命令决定，schema 在 schemas/gw-<命令>.schema.json。
type output struct {
	GW       string    `json:"gw"`
	Command  string    `json:"command"`
	OK       bool      `json:"ok"`
	ExitCode int       `json:"exit_code"`
	Result   any       `json:"result"`
	Errors   []problem `json:"errors"`
}

// problem 是一条需要处理的错误：code 供程序判断，message 说明发生了什么，fix 说明怎么修。
type problem struct {
	Code    string `json:"code"`
	Message string `json:"message"`
	Fix     string `json:"fix,omitempty"`
}

func newOutput(cmd string) *output {
	return &output{GW: Version, Command: cmd, OK: true, ExitCode: exitOK, Errors: []problem{}}
}

// fail 记录一条错误；退出码取已记录的最大值。
func (o *output) fail(code int, p problem) {
	o.OK = false
	if code > o.ExitCode {
		o.ExitCode = code
	}
	o.Errors = append(o.Errors, p)
}

// write 按模式输出并返回退出码。文本模式下 human 写正文，错误写到 stderr。
func (o *output) write(jsonOut bool, stdout, stderr io.Writer, human func(io.Writer)) int {
	if jsonOut {
		enc := json.NewEncoder(stdout)
		enc.SetIndent("", "  ")
		enc.SetEscapeHTML(false)
		if err := enc.Encode(o); err != nil {
			fmt.Fprintf(stderr, "gw %s: cannot write JSON: %v\n", o.Command, err)
			return exitInternal
		}
		return o.ExitCode
	}
	if human != nil {
		human(stdout)
	}
	for _, p := range o.Errors {
		fmt.Fprintf(stderr, "gw %s: %s\n", o.Command, p.Message)
		if p.Fix != "" {
			fmt.Fprintf(stderr, "  fix: %s\n", p.Fix)
		}
	}
	return o.ExitCode
}
