# Scoped Instructions: `core/arch/`

These rules supplement the root `AGENTS.md`.

- Code here controls one ISA: registers, traps, page-table formats, CPU startup and interrupt delivery. No policy.
- An unimplemented hardware function returns an error. If its signature is `void`, change the signature or panic; an empty body makes the caller believe the work happened.
- `target_core` arguments are logical CPU numbers, never bit masks. Convert to an MPIDR, APIC ID or hart mask inside this layer.
- Whatever the boot CPU programs (translation root and control, memory attributes, vector base, interrupt controller, timer) must be programmed equivalently on each secondary CPU. Read it back from the boot CPU instead of repeating constants.
- Changes to CPU startup or IPIs follow `bharat-os-smp-bringup` and must run the four-CPU gate.
