# cross_module_dispatch

Regression suite for generic contract defaults across modules.

`Verbs.af` defines a generic class signing the stdlib `Endpoint`
contract in its own module; `main.af` instantiates it from another
module. The signer does not override `dispatch`, so its init must
resolve the contract's default initializer, `Endpoint._call`.

Before the fix this failed generation with
`variable not found Endpoint._call`: instantiating a cross-module
generic template installs the template's home-module import table, and
the namespace rewrite folds `Endpoint._call` into a single dotted
ident that no lookup table held. GenExpr now falls back to resolving
such a folded ident as the static method reference it is.

The program dispatches one raw request through the default dispatch
and prints `cross module dispatch ok` when the handler's response
comes back intact.

Run it with:

    python3 test/runtime/cross_module_dispatch/run.py
