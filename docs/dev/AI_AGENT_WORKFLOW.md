---
title: Ai_Agent_Workflow
status: Draft
owner: Docs Team
last_updated: "2026-12-24"
tags:
  - docs
see_also: []
---

# Bharat-OS AI Agent Workflow

## Purpose

This guide explains how repository instructions are mapped across coding agents without creating multiple competing sources of truth.

## Canonical and adapter files

| Tool                            | File(s)                                                                               | Role                                                              |
| ------------------------------- | ------------------------------------------------------------------------------------- | ----------------------------------------------------------------- |
| Google Jules                    | `/AGENTS.md`                                                                          | Jules automatically loads the root repository guidance.           |
| OpenAI Codex                    | `/AGENTS.md` plus scoped `AGENTS.md`                                                  | Codex layers instructions from root toward the working directory. |
| Gemini CLI / Gemini Code Assist | `/GEMINI.md`                                                                          | Thin pointer to the canonical rules plus Gemini-specific context. |
| Google Antigravity              | `/.agents/agents.md`, `/.agents/skills/`, `/.agents/workflows/` | Persistent rules, roles, on-demand skills, and slash workflows.   |
| GitHub Copilot                  | `/.github/copilot-instructions.md`, `/.github/instructions/*.instructions.md`         | Repository-wide and path-specific guidance.                       |

The root `AGENTS.md` is the constitution. Tool adapters should summarize and link to it rather than copy the entire document.

## Agent prompt pattern

Use task prompts that identify outcome, issue/ADR, scope, and evidence. Example:

> Implement the requested kernel change. Follow root and scoped AGENTS.md, preserve capability and per-core ownership invariants, support MMU/MMU-Lite/MPU, add regression tests, update affected contracts/docs, and run the mandatory validation gates. Report blocked targets honestly.

## Plan review checklist

Reject an agent plan that omits any applicable item:

- relevant contract/ADR review,
- ownership and lifecycle design,
- capability/trust-boundary analysis,
- MMU/MMU-Lite/MPU impact,
- focused tests,
- five required builds,
- QEMU all-architecture gate,
- documentation update,
- explicit rollback/failure behavior.

## Tooling status

The audit of 2026-12-24 records which gates run, which fail on `developer`, and what each tool proves: [agent-framework-audit-2026-12.md](../reviews/agent-framework-audit-2026-12.md).
