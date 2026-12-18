// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

package llvm

import (
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"testing"
)

func pgoProfdata(t *testing.T) string {
	t.Helper()
	major := strings.Split(Version, ".")[0]
	names := []string{"llvm-profdata-" + major, "llvm-profdata"}
	if config := os.Getenv("LLVM_CONFIG"); config != "" {
		out, err := exec.Command(config, "--bindir").Output()
		if err != nil {
			t.Logf("cannot query %s --bindir: %v", config, err)
		} else {
			names = append([]string{filepath.Join(strings.TrimSpace(string(out)), "llvm-profdata")}, names...)
		}
	}
	for _, name := range names {
		out, err := exec.Command(name, "--version").Output()
		if err == nil && strings.Contains(string(out), "version "+major+".") {
			return name
		}
	}
	t.Skipf("requires llvm-profdata %s (set LLVM_CONFIG or PATH)", major)
	return ""
}

func mergePGOText(t *testing.T, tool, profile string) string {
	t.Helper()
	dir := t.TempDir()
	path := filepath.Join(dir, "train.profdata")
	input := filepath.Join(dir, "train.txt")
	if err := os.WriteFile(input, []byte(profile), 0600); err != nil {
		t.Fatal(err)
	}
	cmd := exec.Command(tool, "merge", "-o", path, input)
	if out, err := cmd.CombinedOutput(); err != nil {
		t.Fatalf("llvm-profdata merge: %v\n%s", err, out)
	}
	return path
}

func TestPGOCounterUpdates(t *testing.T) {
	if err := CheckIRPGOAvailable(); err != nil {
		t.Skip(err)
	}
	for _, atomic := range []bool{false, true} {
		mod := transformationModule(t, "define void @run() { ret void }")
		matched, err := mod.RunPassesWithPGO("default<O0>", TargetMachine{}, PGOOptions{Action: PGOGenerate, AtomicCounters: atomic})
		if err != nil {
			t.Fatal(err)
		}
		if matched != 0 {
			t.Fatalf("generation returned %d matched definitions, want 0", matched)
		}
		if mod.NamedGlobal("__profc_run").IsNil() {
			t.Fatal("missing counter for run")
		}
		if strings.Contains(mod.String(), "atomicrmw add") != atomic {
			t.Fatalf("unexpected IR with AtomicCounters=%v:\n%s", atomic, mod)
		}
	}
}

func TestPGOPipelines(t *testing.T) {
	if err := CheckIRPGOAvailable(); err != nil {
		t.Skip(err)
	}
	tool := pgoProfdata(t)
	const ir = `
declare void @hot()
declare void @cold()
define void @workload(i1 %flag) {
  br i1 %flag, label %t, label %f
t: call void @hot()
   ret void
f: call void @cold()
   ret void
}
define void @idle() { ret void }
define void @unmatched() { call void @cold() ret void }
`
	for _, pipeline := range []string{"default<O2>", "thinlto-pre-link<O2>", "lto-pre-link<O2>"} {
		t.Run(pipeline, func(t *testing.T) {
			gen := transformationModule(t, ir)
			if _, err := gen.RunPassesWithPGO(pipeline, TargetMachine{}, PGOOptions{Action: PGOGenerate, AtomicCounters: true}); err != nil {
				t.Fatal(err)
			}
			if !strings.Contains(gen.String(), "atomicrmw add") {
				t.Fatal("missing atomic counter updates")
			}
			hash := func(name string) uint64 {
				t.Helper()
				data := gen.NamedGlobal("__profd_" + name)
				if data.IsNil() {
					t.Fatalf("missing counter data for %s", name)
				}
				return data.Initializer().Operand(1).ZExtValue()
			}
			work, idle := hash("workload"), hash("idle")
			for _, hot := range []int{99, 1} {
				file := mergePGOText(t, tool, fmt.Sprintf(":ir\nworkload\n%d\n2\n%d\n%d\nidle\n%d\n1\n0\n", work, hot, 100-hot, idle))
				if err := ValidateIRPGOProfile(file); err != nil {
					t.Fatal(err)
				}
				mod := transformationModule(t, ir)
				matched, err := mod.RunPassesWithPGO(pipeline, TargetMachine{}, PGOOptions{Action: PGOUse, ProfileFile: file})
				if err != nil {
					t.Fatal(err)
				}
				if matched != 2 {
					t.Fatalf("matched %d definitions, want 2", matched)
				}
				text := mod.String()
				if !strings.Contains(text, `!"function_entry_count", i64 100`) || !strings.Contains(text, fmt.Sprintf(`!"branch_weights", i32 %d, i32 %d`, hot, 100-hot)) {
					t.Fatalf("unexpected profile annotations for %d/100 hot calls:\n%s", hot, text)
				}
			}
		})
	}
}

func TestPGOInvalidArguments(t *testing.T) {
	mod := transformationModule(t, "define void @run() { ret void }")
	gen := PGOOptions{Action: PGOGenerate}
	for _, tc := range []struct {
		mod      Module
		pipeline string
		opts     PGOOptions
		want     string
	}{
		{Module{}, "default<O2>", gen, "RunPassesWithPGO requires a module"},
		{mod, "default<O2>", PGOOptions{}, "unknown PGO action"},
		{mod, "default<O2>", PGOOptions{Action: PGOUse}, "requires an input profile"},
		{mod, "default<O2>", PGOOptions{Action: PGOGenerate, ProfileFile: "sample"}, "does not take an input profile"},
		{mod, "default<O2>", PGOOptions{Action: PGOUse, ProfileFile: "sample", AtomicCounters: true}, "AtomicCounters requires PGOGenerate"},
		{mod, "default<O2>\x00", gen, "NUL byte"},
		{mod, "default<O2>", PGOOptions{Action: PGOUse, ProfileFile: "bad\x00path"}, "NUL byte"},
	} {
		if _, err := tc.mod.RunPassesWithPGO(tc.pipeline, TargetMachine{}, tc.opts); err == nil || !strings.Contains(err.Error(), tc.want) {
			t.Errorf("pipeline %q options %+v: got %v, want %q", tc.pipeline, tc.opts, err, tc.want)
		}
	}
	if err := ValidateIRPGOProfile("bad\x00path"); err == nil || !strings.Contains(err.Error(), "NUL byte") {
		t.Errorf("profile with a NUL in its path: %v", err)
	}
}

func TestPGODiagnostics(t *testing.T) {
	mod := transformationModule(t, "define void @run() { ret void }")
	missing := filepath.Join(t.TempDir(), "missing")
	use := PGOOptions{Action: PGOUse, ProfileFile: missing}
	reason := CheckIRPGOAvailable()
	if reason != nil {
		if err := ValidateIRPGOProfile(missing); err == nil || err.Error() != reason.Error() {
			t.Fatalf("unavailable profile reader: %v", err)
		}
		if _, err := mod.RunPassesWithPGO("default<O2>", TargetMachine{}, use); err == nil || err.Error() != reason.Error() {
			t.Fatalf("unavailable pipeline: %v", err)
		}
		return
	}
	for _, pipeline := range []string{"unknown-pgo-pass", "default<Os>", "lto-pre-link<Oz>"} {
		if _, err := mod.RunPassesWithPGO(pipeline, TargetMachine{}, use); err == nil {
			t.Errorf("invalid pipeline %q did not produce an error", pipeline)
		}
	}
	if _, err := mod.RunPassesWithPGO("default<O2>", TargetMachine{}, use); err == nil || !strings.Contains(err.Error(), "missing") {
		t.Fatalf("missing profile pass diagnostic: %v", err)
	}
	// An earlier diagnostic on this context must not fail the next pipeline.
	if _, err := mod.RunPassesWithPGO("default<O0>", TargetMachine{}, PGOOptions{Action: PGOGenerate}); err != nil {
		t.Fatalf("generation after a profile error: %v", err)
	}

	file := filepath.Join(t.TempDir(), "text")
	if err := os.WriteFile(file, []byte("not profdata"), 0600); err != nil {
		t.Fatal(err)
	}
	if err := ValidateIRPGOProfile(file); err == nil || !strings.Contains(err.Error(), "indexed LLVM IR") {
		t.Fatalf("invalid format: %v", err)
	}
	frontend := mergePGOText(t, pgoProfdata(t), "run\n1\n1\n10\n")
	if err := ValidateIRPGOProfile(frontend); err == nil || !strings.Contains(err.Error(), "IR instrumentation profile") {
		t.Fatalf("frontend profile: %v", err)
	}
}
