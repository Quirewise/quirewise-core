# Quirewise Core protocol assets (IR, provider, corpus)

This directory holds the normative protocol artefacts owned by `Quirewise::Core`
for the public interface version 0.17.

## Layout

| Path | Purpose |
|---|---|
| `schema/ir-v1.schema.json` | JSON Schema for IR v1. |
| `schema/provider-descriptor.schema.json` | Describes `qw_registry_describe_json()` output. |
| `schema/corpus-manifest.schema.json` | Authoritative corpus manifest schema (see `docs/corpus-policy.md` section 3). |
| `docs/ir-v1.md` | IR v1 specification. |
| `docs/provider-contract.md` | Provider contract. |
| `docs/corpus-policy.md` | Corpus and oracle policy. |
| `docs/adr/ADR-0002-document-ir-v1.md` | Decision record for IR v1. |
| `docs/adr/ADR-0003-provider-contract.md` | Decision record for the provider contract. |

## Conformance references

`QwProviderConformance.corpus` is a logical reference
`corpus/<owner-repo>/<name>@<version>`; `report` is
`reports/<owner-repo>/<name>.json`. The corpus files live in the owning feature
repository under `tests/`; `quirewise-cli/tests/conformance/corpus.lock.json`
records the owner path, version and SHA-256 of every entry, and the CLI
integration runner writes the reports.

## Validation

- `quirewise-check corpus` loads the three schemas from a schema directory and
  fails with exit code 2 when a schema, validator or manifest is missing.
- A manifest entry whose `sha256`/`size` does not match the file, an unknown
  license, a duplicate id or a bogus format fails with exit code 1.
- `quirewise-check` never treats a skipped, excluded or timed-out case as
  passed. Provider metadata output is validated against
  `provider-descriptor.schema.json`; the image provider's magic confidence
  values above 100 are reported as violations (not silently accepted).

## Provenance

The three JSON schemas and the Markdown reference documents are distributed
with this package under the repository's LICENSE (Apache-2.0).
