# Product

<!-- impeccable:product-schema 1 -->

## Platform

Native Windows desktop for x64 and ARM64, with a scriptable companion CLI.
Portable Linux builds exercise SDK and desktop behavior during development.

## Users

Working assumption: people who need to find a file or passage quickly among
local documents and media, and who often have only a fragment of its name or
contents.

## Product Purpose

PlanB Search helps people put a local file or source passage back in view.
Choose a folder, type a fragment, narrow the results, and inspect the source.

## Capabilities and Constraints

- The desktop and CLI use the same installed search SDK as external clients.
- Search takes place on the device. Models are optional and used only from
  local, verified inputs. Local indexes are private and independently deletable.
- Users control which folders are indexed, whether indexing is paused, and
  whether transcription is enabled. Files open on explicit user action.
- Search remains keyboard operable at 100% and 200% font scale. Acquisition,
  partial results, missing models, and fallback have visible states.
- The product exposes CPU and Hardware accelerated (ONNX) choices and the
  confirmed device per feature. Read-only natural language filters can be
  reviewed before use.
