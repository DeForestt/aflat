#!/usr/bin/env python3
"""JsonSerializable deserialization (loadFromJSON).

A class that signs JsonSerializable with @json_field fields can be
loaded from a parsed JSON value through JsonSerializable.loadFromJSON.
Paired with a fallible constructor overload on the signer --

    fn init(const JSON obj) -> Self! {
        const let __l = (my.loadFromJSON(obj))!;
        return my;
    };

-- `new Signer(json)` yields result<Signer>: Ok with every present
key converted into its field, or Err when a present key has the wrong
JSON type or the input is not a JSON object. A missing key leaves the
field's declared default; unknown keys are ignored.

Field values are bound to locals before printing/asserting: reading a
@json_field getter directly inside a format-string interpolation
segfaults (a pre-existing compiler bug, reproduced on unmodified
main; see DESERIALIZE.md in the branch worktree notes).

Run: python3 test/runtime/json_deserialize/run.py
"""
from pathlib import Path
import os
import resource
import subprocess
import tempfile


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]


def limits():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    resource.setrlimit(resource.RLIMIT_AS, (2 * 1024**3, 2 * 1024**3))
    resource.setrlimit(resource.RLIMIT_CPU, (120, 120))
    os.nice(10)


MINT_REQUEST_MAIN = r""".needs <std>
import JSON from "JSON";
import {parse} from "JSON/Parse" under json;
import uni_string from "uni_string";
import JsonSerializable from "JSON/Property";
import json_field, TypedJsonProperty from "JSON/Property/Fields";

class MintKeyRequest signs JsonSerializable {
    @json_field
    adr userId = "";

    fn init() -> Self {
        return my;
    };

    fn init(const JSON obj) -> Self! {
        const let __loaded = (my.loadFromJSON(obj))!;
        return my;
    };
};

fn main() -> int {
    let body = new uni_string("{\"userId\":\"deforestt\"}");
    match (json.parse(body.cstr())) {
        Ok(j) => {
            match (new MintKeyRequest(j)) {
                Ok(req) => {
                    const let uid = new uni_string(req.userId);
                    assert(uid == new uni_string("deforestt"),
                           "userId loaded from parsed JSON");
                },
                Err(e) => {
                    assert(false, "construction from valid JSON failed");
                }
            };
        },
        Err(_) => {
            assert(false, "parse failed");
        }
    };
    return 0;
};
"""

SCALARS_MAIN = r""".needs <std>
import JSON from "JSON";
import {parse} from "JSON/Parse" under json;
import uni_string from "uni_string";
import JsonSerializable from "JSON/Property";
import json_field, TypedJsonProperty from "JSON/Property/Fields";

class Person signs JsonSerializable {
    @json_field
    adr name = "";

    @json_field
    int age = 0;

    @json_field
    bool member = false;

    fn init() -> Self {
        return my;
    };

    fn init(const JSON obj) -> Self! {
        const let __l = (my.loadFromJSON(obj))!;
        return my;
    };
};

// adr fields borrow their bytes from the parsed document, so each
// document is kept alive in this scope while its fields are read
// (the shape the MintKeyRequest case above uses). Returning a loaded
// object from a helper that owns the document would leave the adr
// field dangling once the helper's document is destroyed -- a
// use-after-free that the old JSON teardown leaks happened to mask.
fn main() -> int {
    let full = new uni_string("{\"name\":\"deforestt\",\"age\":33,\"member\":true}");
    match (json.parse(full.cstr())) {
        Ok(j) => {
            match (new Person(j)) {
                Ok(p) => {
                    const let nm = new uni_string(p.name);
                    const int ag = p.age;
                    const bool mb = p.member;
                    assert(nm == new uni_string("deforestt"), "adr field loaded");
                    assert(ag == 33, "int field loaded");
                    assert(mb == true, "bool field loaded");
                },
                Err(e) => {
                    assert(false, "full load failed");
                }
            };
        },
        Err(_) => {
            assert(false, "full parse failed");
        }
    };
    let partial = new uni_string("{\"name\":\"monique\"}");
    match (json.parse(partial.cstr())) {
        Ok(j) => {
            match (new Person(j)) {
                Ok(p) => {
                    const int ag = p.age;
                    const bool mb = p.member;
                    assert(ag == 0, "missing int key keeps default");
                    assert(mb == false, "missing bool key keeps default");
                },
                Err(e) => {
                    assert(false, "partial load failed");
                }
            };
        },
        Err(_) => {
            assert(false, "partial parse failed");
        }
    };
    let extra = new uni_string("{\"name\":\"x\",\"unknown\":true}");
    match (json.parse(extra.cstr())) {
        Ok(j) => {
            match (new Person(j)) {
                Ok(p) => {
                    assert(true, "unknown keys are ignored");
                },
                Err(e) => {
                    assert(false, "unknown key should not fail the load");
                }
            };
        },
        Err(_) => {
            assert(false, "extra parse failed");
        }
    };
    return 0;
};
"""

FAILURES_MAIN = r""".needs <std>
import JSON from "JSON";
import {parse} from "JSON/Parse" under json;
import uni_string from "uni_string";
import {print} from "io" under io;
import JsonSerializable from "JSON/Property";
import json_field, TypedJsonProperty from "JSON/Property/Fields";

class Person signs JsonSerializable {
    @json_field
    adr name = "";

    @json_field
    int age = 0;

    @json_field
    bool member = false;

    fn init() -> Self {
        return my;
    };

    fn init(const JSON obj) -> Self! {
        const let __l = (my.loadFromJSON(obj))!;
        return my;
    };
};

fn load(uni_string body) -> Person! {
    const let j = (json.parse(body.cstr()))!;
    return new Person(j);
};

fn expectErr(uni_string body, const adr label) -> void {
    match (load(body)) {
        Ok(p) => {
            assert(false, "load should have failed");
        },
        Err(e) => {
            io.print(label);
            io.print(": ");
            const let msg = e.render();
            io.print(msg.cstr());
            io.print("\n");
        }
    };
    return;
};

fn main() -> int {
    let b1 = new uni_string("{\"age\":\"old\"}");
    let b2 = new uni_string("{\"member\":1}");
    let b3 = new uni_string("{\"name\":5}");
    let b4 = new uni_string("[1,2]");
    expectErr(b1, "badage");
    expectErr(b2, "badbool");
    expectErr(b3, "badname");
    expectErr(b4, "notobject");
    return 0;
};
"""

DIRECT_LOADER_MAIN = r""".needs <std>
import JSON from "JSON";
import {Object, Number, String} from "JSON" under json;
import unordered_map from "Collections/unordered_map";
import Box from "Memory";
import uni_string from "uni_string";
import JsonSerializable from "JSON/Property";
import json_field, TypedJsonProperty from "JSON/Property/Fields";

class Cfg signs JsonSerializable {
    @json_field
    adr name = "";

    @json_field
    int age = 0;

    fn init() -> Self {
        return my;
    };
};

fn main() -> int {
    const let obj = json.Object(new unordered_map::<adr, Box::<JSON>>());
    const adr kn = "name";
    const adr ka = "age";
    const let __a = obj.set(kn, json.String("deforestt"));
    const let __b = obj.set(ka, json.Number(33));
    let c = new Cfg();
    match c.loadFromJSON(obj) {
        Ok(_) => {
            const let nm = new uni_string(c.name);
            const int ag = c.age;
            assert(nm == new uni_string("deforestt"), "loader set adr field");
            assert(ag == 33, "loader set int field");
        },
        Err(e) => {
            assert(false, "direct loadFromJSON failed");
        }
    };
    const let bad = json.Object(new unordered_map::<adr, Box::<JSON>>());
    const let __c = bad.set(ka, json.String("old"));
    match c.loadFromJSON(bad) {
        Ok(_) => {
            assert(false, "wrong-typed value should fail");
        },
        Err(e) => {
            assert(true, "wrong-typed value failed the load");
        }
    };
    const int ag2 = c.age;
    assert(ag2 == 33, "failed load did not overwrite the field");
    return 0;
};
"""

UNI_FIELD_MAIN = r""".needs <std>
import JSON from "JSON";
import {parse} from "JSON/Parse" under json;
import uni_string from "uni_string";
import JsonSerializable from "JSON/Property";
import json_field, TypedJsonProperty from "JSON/Property/Fields";

class Tagged signs JsonSerializable {
    @json_field
    uni_string tag = "";

    fn init() -> Self {
        return my;
    };

    fn init(const JSON obj) -> Self! {
        const let __l = (my.loadFromJSON(obj))!;
        return my;
    };
};

fn main() -> int {
    let body = new uni_string("{\"tag\":\"vip\"}");
    match (json.parse(body.cstr())) {
        Ok(j) => {
            match (new Tagged(j)) {
                Ok(t) => {
                    assert(true, "uni_string field load accepted");
                },
                Err(e) => {
                    assert(false, "uni_string field load failed");
                }
            };
        },
        Err(_) => {
            assert(false, "parse failed");
        }
    };
    return 0;
};
"""

ROUND_TRIP_MAIN = r""".needs <std>
import JSON from "JSON";
import {parse} from "JSON/Parse" under json;
import uni_string from "uni_string";
import {print} from "io" under io;
import JsonSerializable from "JSON/Property";
import json_field, TypedJsonProperty from "JSON/Property/Fields";

class Person signs JsonSerializable {
    @json_field
    adr name = "";

    @json_field
    int age = 0;

    @json_field
    bool member = false;

    fn init() -> Self {
        return my;
    };

    fn init(const JSON obj) -> Self! {
        const let __l = (my.loadFromJSON(obj))!;
        return my;
    };
};

fn load(uni_string body) -> Person! {
    const let j = (json.parse(body.cstr()))!;
    return new Person(j);
};

fn reload(const uni_string text) -> Person! {
    const let j = (json.parse(text))!;
    return new Person(j);
};

fn main() -> int {
    let full = new uni_string("{\"name\":\"deforestt\",\"age\":33,\"member\":true}");
    match (load(full)) {
        Ok(p) => {
            const let first = p.serialize().stringify();
            const let firstText = new uni_string(first.cstr());
            io.print("first: ");
            io.print(first.cstr());
            io.print("\n");
            match (reload(first)) {
                Ok(p2) => {
                    const let nm = new uni_string(p2.name);
                    const int ag = p2.age;
                    const bool mb = p2.member;
                    assert(nm == new uni_string("deforestt"),
                           "round-trip preserved name");
                    assert(ag == 33, "round-trip preserved age");
                    assert(mb == true, "round-trip preserved member");
                    const let second = p2.serialize().stringify();
                    const let secondText = new uni_string(second.cstr());
                    assert(firstText == secondText,
                           "round-trip JSON text is stable");
                },
                Err(e) => {
                    assert(false, "reload of serialized output failed");
                }
            };
        },
        Err(e) => {
            assert(false, "initial load failed");
        }
    };
    return 0;
};
"""

SERIALIZE_REGRESSION_MAIN = r""".needs <std>
import JSON from "JSON";
import {print} from "io" under io;
import JsonSerializable from "JSON/Property";
import json_field, TypedJsonProperty from "JSON/Property/Fields";

class MintKeyResponse signs JsonSerializable {
    @json_field
    adr key = "";

    fn init() -> Self {
        return my;
    };
};

fn main() -> int {
    let resp = new MintKeyResponse();
    resp.key = "abc123";
    const let out = resp.serialize().stringify();
    io.print("json: ");
    io.print(out.cstr());
    io.print("\n");
    return 0;
};
"""

# Each positive case: (name, source, expected stdout substrings).
# The program must build, exit 0, and print every substring.
POSITIVE = [
    ("MintKeyRequest from parsed JSON (registry shape)",
     MINT_REQUEST_MAIN, []),
    ("adr/int/bool fields, defaults, unknown keys",
     SCALARS_MAIN, []),
    ("wrong types and non-object input fail with named errors",
     FAILURES_MAIN,
     ["badage: Error: JsonSerializable: field 'age' has the wrong JSON type",
      "badbool: Error: JsonSerializable: field 'member' has the wrong JSON type",
      "badname: Error: JsonSerializable: field 'name' has the wrong JSON type",
      "notobject: Error: JsonSerializable: expected a JSON object"]),
    ("loadFromJSON directly on an instance",
     DIRECT_LOADER_MAIN, []),
    ("uni_string field load is accepted",
     UNI_FIELD_MAIN, []),
    ("serialize round-trip is stable",
     ROUND_TRIP_MAIN, []),
    ("serialize-only signer unchanged (registry response shape)",
     SERIALIZE_REGRESSION_MAIN, ['json: {"key":"abc123"}']),
]


def write_project(project: Path, main_source: str):
    (project / "src").mkdir(parents=True)
    (project / "bin").mkdir()
    (project / "aflat.cfg").write_text("[build]\nmain = main\n")
    (project / "src" / "main.af").write_text(main_source)


def build(project: Path):
    return subprocess.run(
        [str(ROOT / "bin/aflat"), "--no-cache", "build"],
        cwd=project, capture_output=True, text=True, timeout=300,
        preexec_fn=limits)


def main():
    for name, source, expect in POSITIVE:
        with tempfile.TemporaryDirectory(prefix="aflat-jsonde-") as temporary:
            project = Path(temporary)
            write_project(project, source)
            result = build(project)
            assert result.returncode == 0, (
                f"{name}: build failed\n{result.stdout}\n{result.stderr}")
            run = subprocess.run([str(project / "bin/a.out")], cwd=project,
                                 capture_output=True, text=True, timeout=60,
                                 preexec_fn=limits)
            assert run.returncode == 0, (
                f"{name}: program exited {run.returncode}\n"
                f"{run.stdout}\n{run.stderr}")
            for needle in expect:
                assert needle in run.stdout, (
                    f"{name}: expected {needle!r} in stdout\n{run.stdout}")
            print(f"json_deserialize {name}: passed", flush=True)


if __name__ == "__main__":
    main()
