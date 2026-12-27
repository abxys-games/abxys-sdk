package main

import (
	"encoding/json"
	"fmt"
	"io"
)

// output is the outer structure of the --json output of every command. The content of result depends on the
// command; its schema is schemas/gw-<command>.schema.json.
type output struct {
	GW       string    `json:"gw"`
	Command  string    `json:"command"`
	OK       bool      `json:"ok"`
	ExitCode int       `json:"exit_code"`
	Result   any       `json:"result"`
	Errors   []problem `json:"errors"`
}

// problem is one error to deal with: code is for programs, message tells what happened, and fix tells how to
// fix it.
type problem struct {
	Code    string `json:"code"`
	Message string `json:"message"`
	Fix     string `json:"fix,omitempty"`
}

func newOutput(cmd string) *output {
	return &output{GW: Version, Command: cmd, OK: true, ExitCode: exitOK, Errors: []problem{}}
}

// fail records an error. The exit code is the highest one recorded.
func (o *output) fail(code int, p problem) {
	o.OK = false
	if code > o.ExitCode {
		o.ExitCode = code
	}
	o.Errors = append(o.Errors, p)
}

// write prints the output in the chosen form and returns the exit code. In text form, human writes the body and
// errors go to stderr.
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
