# Code style

zOS favors compact, readable C++ with explicit ownership and control flow. Existing code is the reference; these conventions guide new work without requiring mechanical reformatting of unrelated code.

- Directories represent subsystem ownership. Files represent concepts; include the subsystem name when otherwise-generic names make navigation ambiguous.
- Keep small standalone programs' `Main.cpp`, local `Contract.hpp`, and linker scripts together. Separate integration fixtures from operational services and drivers.
- Prefer coherent implementation files over pattern-driven fragmentation. Separate substantial, independently understandable responsibilities rather than splitting by line count.
- Use meaningful PascalCase C++ types and functions, snake_case local variables, and `m_` for private member state, following the existing subsystem.
- Use four spaces, LF, a final newline, and no trailing whitespace. Keep braces, initializer spacing, and short guard clauses consistent with surrounding code.
- Use blank lines to separate meaningful phases of work, not every statement. Wrap long expressions at logical boundaries; avoid both excessive vertical formatting and dense, unreadable lines.
- Keep comments focused on intent, ownership, invariants, architecture constraints, or non-obvious decisions. Do not narrate straightforward code.
- Do not introduce generic infrastructure solely to reduce file counts or eliminate superficial repetition. Share a mechanism when multiple real consumers need it.
- Preserve behavior in structural cleanup. Isolate policy, ABI, and lifecycle changes in commits that explicitly describe their effects.
