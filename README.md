<div align="center">

```text
  _    __          __                ____  ____
 | |  / /__  _____/ /_____  _____  / __ \/ __ )
 | | / / _ \/ ___/ __/ __ \/ ___/ / / / / __  |
 | |/ /  __/ /__/ /_/ /_/ / /    / /_/ / /_/ /
 |___/\___/\___/\__/\____/_/    /_____/_____/
```

# ⚡ VectorDB — Local Vector Database & RAG Engine

**A single-file C++17 vector database & Retrieval-Augmented Generation server with from-scratch ANN search, microsecond benchmarking, real-time SSE streaming, and zero required external services.**

[![C++17](https://img.shields.io/badge/C%2B%2B-17-00599C?style=for-the-badge&logo=cplusplus&logoColor=white)](https://en.cppreference.com/w/cpp/17)
[![Ollama](https://img.shields.io/badge/Ollama-Optional-111827?style=for-the-badge&logo=ollama&logoColor=white)](https://ollama.com/)
[![Zero Dependencies](https://img.shields.io/badge/Runtime%20Deps-Zero-10B981?style=for-the-badge)](#quick-start)
[![REST + SSE](https://img.shields.io/badge/API-REST%20%2B%20SSE-7C3AED?style=for-the-badge)](#rest--sse-api)

[Quick Start](#quick-start) • [Architecture](#architecture) • [Algorithms](#search-algorithms--metrics) • [RAG Pipeline](#rag-pipeline-online--offline) • [API](#rest--sse-api) • [Roadmap](#roadmap)

</div>

---

## Why VectorDB?

Most vector database tutorials hide the interesting parts behind heavyweight SDKs, Docker stacks, and cloud API keys. **VectorDB** strips it down to the metal:

- **One C++17 file (`server.cpp`)** — Brute-Force, KD-Tree, and HNSW implemented directly from first principles.
- **Instant visual intuition** — Click anywhere on the interactive 2D scatter plot to query all three algorithms side by side and watch microsecond latencies update live.
- **Real RAG, even offline** — Plug in local **Ollama** (`nomic-embed-text` + `llama3.2`) for neural embeddings and streaming LLM answers, *or* run completely offline with the built-in **128-dim character n-gram feature-hashing embedder** and grounded context streamer.
- **Zero-friction setup** — One PowerShell command fetches header-only deps (`cpp-httplib`, `nlohmann/json`), compiles with MSVC or MinGW-w64, starts the server, and opens the dashboard.

---

## Architecture

```mermaid
flowchart LR
    UI["Web Dashboard (HTML / CSS / JS + Chart.js)"] -->|REST & SSE| API["C++17 HTTP Server (cpp-httplib)"]

    subgraph Core["In-Memory VectorDB (server.cpp)"]
        BF["Brute Force (exact partial sort)"]
        KD["KD-Tree (spatial pruning)"]
        HNSW["HNSW (multi-layer navigable graph)"]
        DOCS["Document Chunk Store (cosine top-k)"]
    end

    API --> BF
    API --> KD
    API --> HNSW
    API --> DOCS

    API -.->|"if running on :11434"| OLLAMA["Ollama (nomic-embed-text / llama3.2)"]
    API -.->|"automatic fallback"| LOCAL["128D N-Gram Hashing + Grounded Stream"]
```

---

## Features at a Glance

| Feature | What It Does |
| --- | --- |
| **3 Search Algorithms** | Compare **Brute-Force**, **KD-Tree**, and **HNSW** side by side on every query |
| **3 Distance Metrics** | Switch between **Euclidean (L2)**, **Cosine**, and **Manhattan (L1)** |
| **9× Benchmark Matrix** | Times every `algorithm × metric` combination in microseconds (`std::chrono`) |
| **Interactive 2D Space** | Pre-seeded with **30 vectors** across 3 semantic clusters (*Technology*, *Nature*, *Music*) — click to query, insert, or delete live |
| **Document RAG + SSE** | Paragraph/sentence-aware chunking (`~300` chars), top-5 cosine retrieval, and live token-by-token streaming |
| **Offline-First Resilience** | Works with zero internet or LLM installed (fallback 128D embedder + graceful handling if Chart.js CDN is unreachable) |
| **Thread-Safe Backend** | `std::mutex`-guarded store, `std::atomic` IDs, per-request HTTP clients, strict JSON & dimension validation, and executable-relative static serving |

---

## Search Algorithms & Metrics

| Algorithm | Approach | Exactness | Complexity Intuition |
| --- | --- | --- | --- |
| **Brute Force** | Scans every vector and selects top-$k$ via `std::partial_sort` | Exact | $O(n \cdot d)$ — rock-solid baseline |
| **KD-Tree** | Recursive median-splitting binary tree with axis-distance pruning | Exact (L1/L2); unpruned fallback for Cosine | Fast in low dimensions; degrades as $d$ grows |
| **HNSW** | Hierarchical multi-layer graph with greedy descent & bidirectional neighbor pruning | Approximate | Scales to high-$d$ via small-world shortcuts *(Euclidean traversal + metric re-rank)* |

**Supported Distance Metrics**
- **Euclidean (L2)** — straight-line distance: $\sqrt{\sum (a_i - b_i)^2}$
- **Cosine** — angular dissimilarity: $1 - \frac{a \cdot b}{\|a\|\|b\|}$
- **Manhattan (L1)** — grid / taxicab distance: $\sum |a_i - b_i|$

---

## RAG Pipeline (Online & Offline)

```text
Paste Document ─► Chunk (~300 chars, paragraph/sentence aware)
                      │
                      ├── Ollama Online?  ─► nomic-embed-text embeddings
                      └── Ollama Offline? ─► 128-dim char n-gram feature hashing (L2-normalized)
                                                  │
Ask Question   ─► Embed Query ─► Cosine Top-5 Retrieval ─► SSE Stream
                                                              ├── Context chunks event
                                                              ├── Token stream (llama3.2 or grounded fallback)
                                                              └── Done event
```

---

## Quick Start

### 1. Clone the repo
```powershell
git clone https://github.com/raviraj82891/Vector.git
cd Vector
```

### 2. Run in one command
```powershell
.\run.ps1
```
`run.ps1` automatically:
1. Downloads `httplib.h` (`v0.14.3`) and `json.hpp` (`v3.11.3`) into `deps/` via `setup.ps1`
2. Detects **MSVC (`cl.exe`)** or **MinGW-w64 (`g++.exe`)** and compiles `server.cpp` into `server.exe` via `build.ps1`
3. Starts the server on `http://localhost:8080`, waits until `/api/stats` responds `200`, and opens your browser

### 3. *(Optional)* Enable full local LLM RAG with Ollama
```powershell
ollama pull nomic-embed-text
ollama pull llama3.2
```
Restart or refresh the dashboard — the header chip automatically flips from **Offline** to **Online**.

### Building with CMake (alternative)
```powershell
cmake -B build
cmake --build build --config Release
```

---

## REST & SSE API

| Method | Endpoint | Purpose |
| --- | --- | --- |
| `GET` | `/api/stats` | Vector count, doc chunk count, dimensions, HNSW stats, Ollama status |
| `GET` | `/api/vectors` | Returns all stored vectors with 2D coordinates for plotting |
| `POST` | `/api/search` | Nearest-neighbor search (`query`, `k`, `algorithm`, `metric`) |
| `POST` | `/api/benchmark` | Benchmarks all 9 `algorithm × metric` combinations (`query`, `k`) |
| `POST` | `/api/insert` | Insert a new vector (`label`, `data`) — enforces matching dimensions |
| `DELETE` | `/api/delete/:id` | Delete a vector by ID and rebuild KD-Tree & HNSW indices |
| `POST` | `/api/documents` | Chunk, embed, and store text (alias: `/api/doc/insert`) |
| `POST` | `/api/ask` | Retrieve top-5 chunks and stream an SSE answer (alias: `/api/doc/ask`) |

### Example Request
```bash
curl -X POST http://localhost:8080/api/search \
  -H "Content-Type: application/json" \
  -d '{"query":[5.0,5.0],"k":5,"algorithm":"hnsw","metric":"euclidean"}'
```

```bash
curl -X POST http://localhost:8080/api/documents \
  -H "Content-Type: application/json" \
  -d '{"text":"HNSW builds a multi-layer proximity graph for fast approximate nearest neighbor search."}'
```

---

## Project Structure

```text
Vector/
├── server.cpp         # Single-file C++17 engine (VectorDB, KD-Tree, HNSW, RAG, HTTP/SSE)
├── public/
│   ├── index.html     # Two-tab dashboard (Vector Explorer & Document RAG)
│   ├── style.css      # Dark glassmorphic UI theme
│   └── app.js         # Chart.js scatter plot, REST client, SSE stream parser
├── setup.ps1          # Downloads header-only cpp-httplib & nlohmann/json into deps/
├── build.ps1          # Auto-detects MSVC or MinGW-w64 and compiles server.exe
├── run.ps1            # One-command setup, build, launch, and browser opener
└── CMakeLists.txt     # Cross-platform CMake build configuration
```

---

## Roadmap

- [ ] Persistent disk storage (serialize/reload vectors, HNSW graph, and document chunks)
- [ ] Index document chunks with HNSW instead of linear cosine scan
- [ ] Recall@k vs. latency benchmarking suite on 10k–100k vectors
- [ ] 2D projection (PCA / UMAP) for visualizing high-dimensional text embeddings
- [ ] Native HNSW cosine construction option (avoiding Euclidean-to-Cosine re-rank gap)

---

## Built With

- [cpp-httplib](https://github.com/yhirose/cpp-httplib) — Single-header C++ HTTP server & client
- [nlohmann/json](https://github.com/nlohmann/json) — Modern C++ JSON library
- [Chart.js](https://www.chartjs.org/) — Interactive 2D scatter visualization
- [Ollama](https://ollama.com/) — Optional local embeddings & LLM inference

<div align="center">

<sub>Built from scratch to explore how modern vector databases and RAG pipelines actually work under the hood.</sub>

</div>
