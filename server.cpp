/*
 * Local Vector Database Demo — C++ Server
 * =========================================
 * A single-file educational vector database with:
 *   - Brute-force, KD-Tree, and HNSW search
 *   - Cosine, Euclidean, Manhattan distance metrics
 *   - Ollama integration for embeddings + RAG chat
 *   - REST API served on http://localhost:8080
 *
 * Dependencies (header-only, in deps/):
 *   - cpp-httplib  (httplib.h)
 *   - nlohmann/json (json.hpp)
 *
 * Build: see build.ps1 or CMakeLists.txt
 */

// -- Must define these BEFORE including httplib.h on Windows --
#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601  // Windows 7+
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#ifdef _MSC_VER
#pragma comment(lib, "ws2_32.lib")
#endif
#endif

// MinGW win32 thread model polyfill for std::mutex and std::lock_guard if missing
#if defined(_WIN32) && defined(__GNUC__) && !defined(_GLIBCXX_HAS_GTHREADS)
#ifndef _MINGW_MUTEX_POLYFILL_
#define _MINGW_MUTEX_POLYFILL_
namespace std {
    class mutex {
        CRITICAL_SECTION cs;
    public:
        mutex() { InitializeCriticalSection(&cs); }
        ~mutex() { DeleteCriticalSection(&cs); }
        mutex(const mutex&) = delete;
        mutex& operator=(const mutex&) = delete;
        void lock() { EnterCriticalSection(&cs); }
        void unlock() { LeaveCriticalSection(&cs); }
        bool try_lock() { return TryEnterCriticalSection(&cs) != 0; }
    };

    template<typename Mutex>
    class lock_guard {
        Mutex& m;
    public:
        explicit lock_guard(Mutex& m) : m(m) { m.lock(); }
        ~lock_guard() { m.unlock(); }
        lock_guard(const lock_guard&) = delete;
        lock_guard& operator=(const lock_guard&) = delete;
    };
}
#define _GLIBCXX_HAS_GTHREADS 1
#endif
#endif

#include "deps/httplib.h"
#include "deps/json.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <limits>
#include <mutex>
#include <numeric>
#include <queue>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using json = nlohmann::json;
using Clock = std::chrono::high_resolution_clock;

// ============================================================================
// Configuration
// ============================================================================
static const int    SERVER_PORT         = 8080;
static const char*  OLLAMA_HOST         = "localhost";
static const int    OLLAMA_PORT         = 11434;
static const char*  EMBED_MODEL         = "nomic-embed-text";
static const char*  CHAT_MODEL          = "llama3.2";
static const int    RAG_TOP_K           = 5;
static const int    CHUNK_SIZE          = 300;  // chars per chunk (approx)

// ============================================================================
// Vector Data
// ============================================================================
struct Vector {
    int id;
    std::string label;
    std::vector<float> data;
    // 2D projection for charting (first 2 dims, or PCA if higher-dim)
    float x2d = 0.0f, y2d = 0.0f;
};

struct SearchResult {
    int id;
    std::string label;
    float distance;
    float x2d, y2d;
};

// ============================================================================
// Distance Metrics
// ============================================================================
enum class Metric { COSINE, EUCLIDEAN, MANHATTAN };

Metric parseMetric(const std::string& s) {
    if (s == "cosine")    return Metric::COSINE;
    if (s == "manhattan")  return Metric::MANHATTAN;
    return Metric::EUCLIDEAN;
}

std::string metricName(Metric m) {
    switch(m) {
        case Metric::COSINE:    return "cosine";
        case Metric::EUCLIDEAN: return "euclidean";
        case Metric::MANHATTAN: return "manhattan";
    }
    return "euclidean";
}

float cosineDistance(const std::vector<float>& a, const std::vector<float>& b) {
    float dot = 0, na = 0, nb = 0;
    for (size_t i = 0; i < a.size() && i < b.size(); i++) {
        dot += a[i] * b[i];
        na  += a[i] * a[i];
        nb  += b[i] * b[i];
    }
    float denom = std::sqrt(na) * std::sqrt(nb);
    if (denom < 1e-10f) return 1.0f;
    return 1.0f - (dot / denom);
}

float euclideanDistance(const std::vector<float>& a, const std::vector<float>& b) {
    float sum = 0;
    for (size_t i = 0; i < a.size() && i < b.size(); i++) {
        float d = a[i] - b[i];
        sum += d * d;
    }
    return std::sqrt(sum);
}

float manhattanDistance(const std::vector<float>& a, const std::vector<float>& b) {
    float sum = 0;
    for (size_t i = 0; i < a.size() && i < b.size(); i++) {
        sum += std::fabs(a[i] - b[i]);
    }
    return sum;
}

using DistFunc = std::function<float(const std::vector<float>&, const std::vector<float>&)>;

DistFunc getDistFunc(Metric m) {
    switch(m) {
        case Metric::COSINE:    return cosineDistance;
        case Metric::EUCLIDEAN: return euclideanDistance;
        case Metric::MANHATTAN: return manhattanDistance;
    }
    return euclideanDistance;
}

// ============================================================================
// Brute-Force Search
// ============================================================================
std::vector<SearchResult> bruteForceSearch(
    const std::vector<Vector>& vectors,
    const std::vector<float>& query,
    int k, DistFunc dist)
{
    // Compute distances to all vectors
    std::vector<std::pair<float, int>> dists;
    dists.reserve(vectors.size());
    for (size_t i = 0; i < vectors.size(); i++) {
        float d = dist(query, vectors[i].data);
        dists.push_back(std::make_pair(d, (int)i));
    }
    // Partial sort to get top-k
    if ((int)dists.size() > k) {
        std::partial_sort(dists.begin(), dists.begin() + k, dists.end());
    } else {
        std::sort(dists.begin(), dists.end());
    }
    std::vector<SearchResult> results;
    int n = std::min(k, (int)dists.size());
    for (int i = 0; i < n; i++) {
        auto& v = vectors[dists[i].second];
        SearchResult sr; sr.id = v.id; sr.label = v.label; sr.distance = dists[i].first; sr.x2d = v.x2d; sr.y2d = v.y2d;
        results.push_back(sr);
    }
    return results;
}

// ============================================================================
// KD-Tree
// ============================================================================
struct KDNode {
    int vecIdx;       // index into the vectors array
    int splitDim;
    float splitVal;
    KDNode* left  = nullptr;
    KDNode* right = nullptr;
    ~KDNode() { delete left; delete right; }
};

class KDTree {
public:
    KDNode* root = nullptr;
    const std::vector<Vector>* vecs = nullptr;
    int dims = 0;

    void build(const std::vector<Vector>& vectors) {
        delete root;
        root = nullptr;
        vecs = &vectors;
        if (vectors.empty()) return;
        dims = (int)vectors[0].data.size();
        std::vector<int> indices(vectors.size());
        std::iota(indices.begin(), indices.end(), 0);
        root = buildRec(indices, 0);
    }

    std::vector<SearchResult> search(
        const std::vector<float>& query, int k, DistFunc dist, bool canPrune = true) const
    {
        if (!root || !vecs || k <= 0) return {};
        // Max-heap of (distance, index)
        std::priority_queue<std::pair<float,int>> heap;
        searchRec(root, query, k, dist, canPrune, heap);

        std::vector<SearchResult> results;
        while (!heap.empty()) {
            float d = heap.top().first;
            int idx = heap.top().second;
            heap.pop();
            const Vector& v = (*vecs)[idx];
            SearchResult sr; sr.id = v.id; sr.label = v.label; sr.distance = d; sr.x2d = v.x2d; sr.y2d = v.y2d;
            results.push_back(sr);
        }
        std::reverse(results.begin(), results.end());
        return results;
    }

    ~KDTree() { delete root; }

private:
    KDNode* buildRec(std::vector<int>& indices, int depth) {
        if (indices.empty()) return nullptr;
        int dim = depth % dims;
        // Sort by split dimension
        std::sort(indices.begin(), indices.end(), [&](int a, int b) {
            float va = dim < (int)(*vecs)[a].data.size() ? (*vecs)[a].data[dim] : 0.0f;
            float vb = dim < (int)(*vecs)[b].data.size() ? (*vecs)[b].data[dim] : 0.0f;
            return va < vb;
        });
        int mid = (int)indices.size() / 2;
        KDNode* node = new KDNode();
        node->vecIdx = indices[mid];
        node->splitDim = dim;
        node->splitVal = dim < (int)(*vecs)[indices[mid]].data.size()
            ? (*vecs)[indices[mid]].data[dim] : 0.0f;

        std::vector<int> leftIdx(indices.begin(), indices.begin() + mid);
        std::vector<int> rightIdx(indices.begin() + mid + 1, indices.end());
        node->left  = buildRec(leftIdx, depth + 1);
        node->right = buildRec(rightIdx, depth + 1);
        return node;
    }

    void searchRec(
        KDNode* node,
        const std::vector<float>& query,
        int k, DistFunc dist, bool canPrune,
        std::priority_queue<std::pair<float,int>>& heap) const
    {
        if (!node) return;
        float d = dist(query, (*vecs)[node->vecIdx].data);
        if ((int)heap.size() < k) {
            heap.push(std::make_pair(d, node->vecIdx));
        } else if (d < heap.top().first) {
            heap.pop();
            heap.push(std::make_pair(d, node->vecIdx));
        }

        float qVal = node->splitDim < (int)query.size() ? query[node->splitDim] : 0.0f;
        float diff = qVal - node->splitVal;
        KDNode* first  = diff <= 0 ? node->left  : node->right;
        KDNode* second = diff <= 0 ? node->right  : node->left;

        searchRec(first, query, k, dist, canPrune, heap);

        // Check if we need to search the other branch (only valid for L1/L2 metrics)
        float worstDist = (int)heap.size() < k
            ? std::numeric_limits<float>::max()
            : heap.top().first;
        if (!canPrune || std::fabs(diff) < worstDist) {
            searchRec(second, query, k, dist, canPrune, heap);
        }
    }
};

// ============================================================================
// HNSW (Hierarchical Navigable Small World) — Educational Implementation
// ============================================================================
class HNSW {
public:
    int M = 16;             // max connections per layer
    int efConstruction = 200;
    float mL = 1.0f / std::log(16.0f);  // level multiplier
    int maxLevel = 0;
    int entryPoint = -1;

    struct Node {
        int vecIdx;
        std::vector<std::vector<int>> neighbors; // neighbors[layer]
    };

    std::vector<Node> nodes;
    const std::vector<Vector>* vecs = nullptr;
    std::mt19937 rng{42};

    void build(const std::vector<Vector>& vectors) {
        vecs = &vectors;
        nodes.clear();
        maxLevel = 0;
        entryPoint = -1;
        for (size_t i = 0; i < vectors.size(); i++) {
            insert((int)i);
        }
    }

    void insert(int vecIdx) {
        int level = randomLevel();
        Node node;
        node.vecIdx = vecIdx;
        node.neighbors.resize(level + 1);
        int nodeId = (int)nodes.size();
        nodes.push_back(node);

        if (entryPoint < 0) {
            entryPoint = nodeId;
            maxLevel = level;
            return;
        }

        DistFunc dist = euclideanDistance; // internal HNSW always uses euclidean

        // Greedy traverse from top to insertion level
        int curr = entryPoint;
        for (int lev = maxLevel; lev > level; lev--) {
            curr = greedyClosest(curr, vecIdx, lev, dist);
        }

        // Insert at each level from `level` down to 0
        for (int lev = std::min(level, maxLevel); lev >= 0; lev--) {
            auto candidates = searchLayer(curr, vecIdx, efConstruction, lev, dist);
            // Select M nearest
            auto neighbors = selectNeighbors(candidates, M);
            nodes[nodeId].neighbors[lev] = neighbors;
            // Bidirectional links
            for (int nb : neighbors) {
                if (lev < (int)nodes[nb].neighbors.size()) {
                    nodes[nb].neighbors[lev].push_back(nodeId);
                    // Prune if too many connections
                    if ((int)nodes[nb].neighbors[lev].size() > M * 2) {
                        pruneNeighbors(nb, lev, dist);
                    }
                }
            }
            if (!candidates.empty()) {
                curr = candidates[0].second;
            }
        }

        if (level > maxLevel) {
            maxLevel = level;
            entryPoint = nodeId;
        }
    }

    std::vector<SearchResult> search(
        const std::vector<float>& query, int k, DistFunc userDist) const
    {
        if (entryPoint < 0 || !vecs) return {};
        DistFunc dist = euclideanDistance; // internal traversal

        int curr = entryPoint;
        for (int lev = maxLevel; lev > 0; lev--) {
            curr = greedyClosest(curr, query, lev, dist);
        }

        // Search at layer 0
        auto candidates = searchLayerQ(curr, query, std::max(k * 2, 50), 0, dist);

        // Re-rank with user's distance metric
        std::vector<std::pair<float,int>> ranked;
        for (size_t ci = 0; ci < candidates.size(); ci++) {
            int nodeId = candidates[ci].second;
            float ud = userDist(query, (*vecs)[nodes[nodeId].vecIdx].data);
            ranked.push_back(std::make_pair(ud, nodeId));
        }
        std::sort(ranked.begin(), ranked.end());

        std::vector<SearchResult> results;
        for (int i = 0; i < std::min(k, (int)ranked.size()); i++) {
            const Vector& v = (*vecs)[nodes[ranked[i].second].vecIdx];
            SearchResult sr; sr.id = v.id; sr.label = v.label; sr.distance = ranked[i].first; sr.x2d = v.x2d; sr.y2d = v.y2d;
            results.push_back(sr);
        }
        return results;
    }

private:
    int randomLevel() {
        std::uniform_real_distribution<float> d(0.0f, 1.0f);
        int level = 0;
        while (d(rng) < 0.5f && level < 6) level++;
        return level;
    }

    int greedyClosest(int start, int queryVecIdx, int level, DistFunc dist) const {
        return greedyClosest(start, (*vecs)[queryVecIdx].data, level, dist);
    }

    int greedyClosest(int start, const std::vector<float>& query, int level, DistFunc dist) const {
        int curr = start;
        float currDist = dist(query, (*vecs)[nodes[curr].vecIdx].data);
        bool changed = true;
        while (changed) {
            changed = false;
            if (level < (int)nodes[curr].neighbors.size()) {
                for (int nb : nodes[curr].neighbors[level]) {
                    float nd = dist(query, (*vecs)[nodes[nb].vecIdx].data);
                    if (nd < currDist) {
                        currDist = nd;
                        curr = nb;
                        changed = true;
                    }
                }
            }
        }
        return curr;
    }

    // Search layer using a vec index (for insertion)
    std::vector<std::pair<float,int>> searchLayer(
        int entry, int queryVecIdx, int ef, int level, DistFunc dist) const
    {
        return searchLayerQ(entry, (*vecs)[queryVecIdx].data, ef, level, dist);
    }

    // Search layer using a raw query vector
    std::vector<std::pair<float,int>> searchLayerQ(
        int entry, const std::vector<float>& query, int ef, int level, DistFunc dist) const
    {
        std::unordered_set<int> visited;
        // Min-heap for candidates, max-heap for results
        typedef std::pair<float,int> FIPair;
        struct CmpMin { bool operator()(const FIPair& a, const FIPair& b) const { return a.first > b.first; } };
        struct CmpMax { bool operator()(const FIPair& a, const FIPair& b) const { return a.first < b.first; } };
        std::priority_queue<FIPair, std::vector<FIPair>, CmpMin> candidates;
        std::priority_queue<FIPair, std::vector<FIPair>, CmpMax> results;

        float d = dist(query, (*vecs)[nodes[entry].vecIdx].data);
        candidates.push(std::make_pair(d, entry));
        results.push(std::make_pair(d, entry));
        visited.insert(entry);

        while (!candidates.empty()) {
            float cd = candidates.top().first;
            int cNode = candidates.top().second;
            candidates.pop();

            if (cd > results.top().first && (int)results.size() >= ef) break;

            if (level < (int)nodes[cNode].neighbors.size()) {
                for (int nb : nodes[cNode].neighbors[level]) {
                    if (visited.count(nb)) continue;
                    visited.insert(nb);
                    float nd = dist(query, (*vecs)[nodes[nb].vecIdx].data);
                    if ((int)results.size() < ef || nd < results.top().first) {
                        candidates.push(std::make_pair(nd, nb));
                        results.push(std::make_pair(nd, nb));
                        if ((int)results.size() > ef) results.pop();
                    }
                }
            }
        }

        std::vector<std::pair<float,int>> res;
        while (!results.empty()) {
            res.push_back(results.top());
            results.pop();
        }
        std::sort(res.begin(), res.end());
        return res;
    }

    std::vector<int> selectNeighbors(
        const std::vector<std::pair<float,int>>& candidates, int m) const
    {
        std::vector<int> result;
        for (int i = 0; i < std::min(m, (int)candidates.size()); i++) {
            result.push_back(candidates[i].second);
        }
        return result;
    }

    void pruneNeighbors(int nodeId, int level, DistFunc dist) {
        auto& nbs = nodes[nodeId].neighbors[level];
        std::vector<std::pair<float,int>> scored;
        for (int nb : nbs) {
            float d = dist((*vecs)[nodes[nodeId].vecIdx].data, (*vecs)[nodes[nb].vecIdx].data);
            scored.push_back(std::make_pair(d, nb));
        }
        std::sort(scored.begin(), scored.end());
        nbs.clear();
        for (int i = 0; i < std::min(M, (int)scored.size()); i++) {
            nbs.push_back(scored[i].second);
        }
    }
};

// ============================================================================
// Document Store (for RAG)
// ============================================================================
struct DocChunk {
    int id;
    std::string text;
    std::vector<float> embedding;
};

// ============================================================================
// VectorDB — Main Database Class
// ============================================================================
class VectorDB {
public:
    std::vector<Vector> vectors;
    KDTree kdtree;
    HNSW hnsw;
    std::vector<DocChunk> documents;
    std::mutex mtx;
    std::atomic<int> nextVecId{1};
    std::atomic<int> nextDocId{1};

    void loadDemoVectors() {
        // 30 clustered 2D vectors for educational visualization
        // Cluster 1: "Technology" (top-right area)
        addVec("GPU Computing",     {7.2f, 8.1f});
        addVec("Neural Networks",   {7.8f, 7.5f});
        addVec("Deep Learning",     {8.1f, 8.3f});
        addVec("Machine Learning",  {6.9f, 7.8f});
        addVec("Computer Vision",   {7.5f, 8.8f});
        addVec("NLP",               {8.4f, 7.2f});
        addVec("Transformers",      {7.6f, 7.0f});
        addVec("Reinforcement",     {8.0f, 8.6f});
        addVec("Robotics AI",       {6.5f, 8.0f});
        addVec("Data Science",      {7.0f, 7.3f});

        // Cluster 2: "Nature" (bottom-left area)
        addVec("Ocean Waves",       {1.5f, 2.0f});
        addVec("Forest Trees",      {2.0f, 1.5f});
        addVec("Mountain Peak",     {1.8f, 2.5f});
        addVec("River Flow",        {2.3f, 1.8f});
        addVec("Desert Sand",       {1.2f, 1.3f});
        addVec("Coral Reef",        {2.5f, 2.3f});
        addVec("Rainforest",        {1.9f, 1.7f});
        addVec("Glacier Ice",       {1.4f, 2.8f});
        addVec("Volcanic Ash",      {2.1f, 1.2f});
        addVec("Prairie Grass",     {2.7f, 1.9f});

        // Cluster 3: "Music" (center area)
        addVec("Jazz Piano",        {4.5f, 5.0f});
        addVec("Rock Guitar",       {5.0f, 4.5f});
        addVec("Classical Violin",  {4.2f, 5.5f});
        addVec("Electronic Beat",   {5.3f, 4.8f});
        addVec("Blues Harmonica",    {4.8f, 5.2f});
        addVec("Opera Voice",       {4.0f, 5.8f});
        addVec("Drum Solo",         {5.5f, 4.2f});
        addVec("Folk Acoustic",     {4.6f, 5.4f});
        addVec("Hip Hop Flow",      {5.2f, 4.0f});
        addVec("Ambient Synth",     {4.3f, 5.1f});

        rebuildIndices();
    }

    void addVec(const std::string& label, const std::vector<float>& data) {
        Vector v;
        v.id = nextVecId++;
        v.label = label;
        v.data = data;
        v.x2d = data.size() >= 1 ? data[0] : 0.0f;
        v.y2d = data.size() >= 2 ? data[1] : 0.0f;
        vectors.push_back(v);
    }

    int insertVector(const std::string& label, const std::vector<float>& data) {
        std::lock_guard<std::mutex> lock(mtx);
        int id = nextVecId++;
        Vector v;
        v.id = id;
        v.label = label;
        v.data = data;
        v.x2d = data.size() >= 1 ? data[0] : 0.0f;
        v.y2d = data.size() >= 2 ? data[1] : 0.0f;
        vectors.push_back(v);
        rebuildIndices();
        return id;
    }

    bool deleteVector(int id) {
        std::lock_guard<std::mutex> lock(mtx);
        auto it = std::find_if(vectors.begin(), vectors.end(),
            [id](const Vector& v){ return v.id == id; });
        if (it == vectors.end()) return false;
        vectors.erase(it);
        rebuildIndices();
        return true;
    }

    void rebuildIndices() {
        kdtree.build(vectors);
        hnsw.build(vectors);
    }

    struct TimedResult {
        std::vector<SearchResult> results;
        double microseconds;
    };

    TimedResult search(const std::string& algo, const std::vector<float>& query,
                       int k, Metric metric)
    {
        std::lock_guard<std::mutex> lock(mtx);
        auto dist = getDistFunc(metric);
        auto t0 = Clock::now();
        std::vector<SearchResult> results;

        if (algo == "bruteforce") {
            results = bruteForceSearch(vectors, query, k, dist);
        } else if (algo == "kdtree") {
            results = kdtree.search(query, k, dist, metric != Metric::COSINE);
        } else if (algo == "hnsw") {
            results = hnsw.search(query, k, dist);
        }

        auto t1 = Clock::now();
        double us = std::chrono::duration<double, std::micro>(t1 - t0).count();
        TimedResult tr; tr.results = results; tr.microseconds = us;
        return tr;
    }

    int getDocCount() {
        std::lock_guard<std::mutex> lock(mtx);
        return (int)documents.size();
    }

    int getVectorDims() {
        std::lock_guard<std::mutex> lock(mtx);
        return vectors.empty() ? 0 : (int)vectors[0].data.size();
    }

    // Document operations
    int addDocument(const std::string& text, const std::vector<std::vector<float>>& embeddings,
                    const std::vector<std::string>& chunks, int* totalOut = nullptr) {
        std::lock_guard<std::mutex> lock(mtx);
        int count = 0;
        for (size_t i = 0; i < chunks.size() && i < embeddings.size(); i++) {
            DocChunk dc;
            dc.id = nextDocId++;
            dc.text = chunks[i];
            dc.embedding = embeddings[i];
            documents.push_back(dc);
            count++;
        }
        if (totalOut) *totalOut = (int)documents.size();
        return count;
    }

    std::vector<std::pair<float, std::string>> retrieveChunks(
        const std::vector<float>& queryEmb, int topK)
    {
        std::lock_guard<std::mutex> lock(mtx);
        std::vector<std::pair<float, int>> scored;
        for (size_t i = 0; i < documents.size(); i++) {
            float d = cosineDistance(queryEmb, documents[i].embedding);
            scored.push_back(std::make_pair(d, (int)i));
        }
        std::partial_sort(scored.begin(),
            scored.begin() + std::min(topK, (int)scored.size()),
            scored.end());

        std::vector<std::pair<float, std::string>> results;
        for (int i = 0; i < std::min(topK, (int)scored.size()); i++) {
            results.push_back(std::make_pair(scored[i].first, documents[scored[i].second].text));
        }
        return results;
    }

    json getStats() {
        std::lock_guard<std::mutex> lock(mtx);
        json stats;
        stats["vector_count"] = vectors.size();
        stats["document_chunks"] = documents.size();
        stats["dimensions"] = vectors.empty() ? 0 : (int)vectors[0].data.size();
        stats["hnsw_nodes"] = hnsw.nodes.size();
        stats["hnsw_max_level"] = hnsw.maxLevel;
        stats["algorithms"] = {"bruteforce", "kdtree", "hnsw"};
        stats["metrics"] = {"cosine", "euclidean", "manhattan"};
        return stats;
    }
};

// ============================================================================
// Text Chunker
// ============================================================================
std::vector<std::string> chunkText(const std::string& text, int chunkSize = CHUNK_SIZE) {
    std::vector<std::string> chunks;
    // Split by double newlines first (paragraphs)
    std::vector<std::string> paragraphs;
    std::istringstream iss(text);
    std::string line, para;
    while (std::getline(iss, line)) {
        if (line.empty() && !para.empty()) {
            paragraphs.push_back(para);
            para.clear();
        } else {
            if (!para.empty()) para += " ";
            para += line;
        }
    }
    if (!para.empty()) paragraphs.push_back(para);

    // Merge small paragraphs or split large ones
    std::string current;
    for (auto& p : paragraphs) {
        if (current.size() + p.size() < (size_t)chunkSize) {
            if (!current.empty()) current += " ";
            current += p;
        } else {
            if (!current.empty()) chunks.push_back(current);
            if ((int)p.size() > chunkSize) {
                // Split long paragraph at sentence boundaries
                size_t pos = 0;
                while (pos < p.size()) {
                    size_t end = std::min(pos + chunkSize, p.size());
                    // Try to break at sentence end
                    if (end < p.size()) {
                        size_t dot = p.rfind('.', end);
                        if (dot != std::string::npos && dot > pos + chunkSize/2) {
                            end = dot + 1;
                        }
                    }
                    chunks.push_back(p.substr(pos, end - pos));
                    pos = end;
                    while (pos < p.size() && p[pos] == ' ') pos++;
                }
                current.clear();
            } else {
                current = p;
            }
        }
    }
    if (!current.empty()) chunks.push_back(current);
    return chunks;
}

// ============================================================================
// Ollama Client
// ============================================================================
class OllamaClient {
public:
    static httplib::Client makeClient(int readTimeoutSec = 120) {
        httplib::Client cli(OLLAMA_HOST, OLLAMA_PORT);
        cli.set_connection_timeout(1);
        cli.set_read_timeout(readTimeoutSec);
        return cli;
    }

    bool isAvailable() const {
        auto cli = makeClient(2);
        auto res = cli.Get("/");
        return res && res->status == 200;
    }

    // Fallback 128-dim deterministic feature-hashing embedding (when Ollama is offline)
    static std::vector<float> fallbackEmbed(const std::string& text) {
        const int dim = 128;
        std::vector<float> vec(dim, 0.0f);
        std::string lower = text;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c){ return std::tolower(c); });
        
        for (size_t i = 0; i < lower.length(); ++i) {
            uint32_t h1 = (uint32_t)(unsigned char)lower[i] * 2654435761u;
            vec[h1 % dim] += 1.0f;
            if (i + 1 < lower.length()) {
                uint32_t h2 = ((uint32_t)(unsigned char)lower[i] << 8 | (uint32_t)(unsigned char)lower[i+1]) * 2654435761u;
                vec[h2 % dim] += 1.5f;
            }
            if (i + 2 < lower.length()) {
                uint32_t h3 = ((uint32_t)(unsigned char)lower[i] << 16 | (uint32_t)(unsigned char)lower[i+1] << 8 | (uint32_t)(unsigned char)lower[i+2]) * 2654435761u;
                vec[h3 % dim] += 2.0f;
            }
        }
        float norm = 0.0f;
        for (float v : vec) norm += v * v;
        norm = std::sqrt(norm);
        if (norm > 1e-6f) {
            for (float& v : vec) v /= norm;
        }
        return vec;
    }

    // Get embeddings for a list of texts (single round-trip; falls back if Ollama is offline)
    std::vector<std::vector<float>> embed(const std::vector<std::string>& texts, bool* usedOllama = nullptr) const {
        std::vector<std::vector<float>> result;
        if (usedOllama) *usedOllama = false;
        {
            auto cli = makeClient(120);
            json req;
            req["model"] = EMBED_MODEL;
            req["input"] = texts;
            auto res = cli.Post("/api/embed", req.dump(), "application/json");
            if (res && res->status == 200) {
                auto body = json::parse(res->body, nullptr, false);
                if (!body.is_discarded()) {
                    if (body.contains("embeddings") && body["embeddings"].is_array()) {
                        for (auto& emb : body["embeddings"]) {
                            if (emb.is_array()) {
                                result.push_back(emb.get<std::vector<float>>());
                            }
                        }
                    } else if (body.contains("embedding") && body["embedding"].is_array()) {
                        result.push_back(body["embedding"].get<std::vector<float>>());
                    }
                }
            }
        }
        if (result.size() == texts.size() && !result.empty()) {
            if (usedOllama) *usedOllama = true;
            return result;
        }
        // Fallback vectorizer if Ollama is unavailable or returned empty
        result.clear();
        for (const auto& t : texts) {
            result.push_back(fallbackEmbed(t));
        }
        return result;
    }

    // Single text embedding
    std::vector<float> embedSingle(const std::string& text, bool* usedOllama = nullptr) const {
        auto res = embed({text}, usedOllama);
        return res.empty() ? fallbackEmbed(text) : res[0];
    }
};

// ============================================================================
// Global instances
// ============================================================================
static VectorDB db;
static OllamaClient ollama;

// ============================================================================
// Helpers
// ============================================================================
static std::string getPublicDir() {
#ifdef _WIN32
    char buf[MAX_PATH] = {0};
    DWORD len = GetModuleFileNameA(nullptr, buf, MAX_PATH);
    if (len > 0 && len < MAX_PATH) {
        std::string exePath(buf, len);
        size_t pos = exePath.find_last_of("\\/");
        if (pos != std::string::npos) {
            return exePath.substr(0, pos) + "\\public";
        }
    }
#endif
    return "./public";
}

static bool parseFloatVector(const json& j, std::vector<float>& out) {
    if (!j.is_array() || j.empty()) return false;
    out.clear();
    out.reserve(j.size());
    for (const auto& item : j) {
        if (!item.is_number()) return false;
        float val = item.get<float>();
        if (!std::isfinite(val)) return false;
        out.push_back(val);
    }
    return true;
}

static bool isValidAlgorithm(const std::string& algo) {
    return algo == "bruteforce" || algo == "kdtree" || algo == "hnsw";
}

// ============================================================================
// REST API Setup
// ============================================================================
void setupRoutes(httplib::Server& svr) {
    // Serve static files from public/ relative to executable directory
    const std::string publicDir = getPublicDir();
    svr.set_mount_point("/", publicDir);

    // ---- CORS headers ----
    svr.set_post_routing_handler([](const httplib::Request& req, httplib::Response& res) {
        res.set_header("Access-Control-Allow-Origin", "*");
        res.set_header("Access-Control-Allow-Methods", "GET, POST, DELETE, OPTIONS");
        res.set_header("Access-Control-Allow-Headers", "Content-Type");
    });

    // ---- OPTIONS (CORS preflight) ----
    svr.Options(".*", [](const httplib::Request&, httplib::Response& res) {
        res.status = 204;
    });

    // ====================================================================
    // GET /api/stats — Database statistics
    // ====================================================================
    svr.Get("/api/stats", [](const httplib::Request&, httplib::Response& res) {
        json stats = db.getStats();
        stats["ollama_available"] = ollama.isAvailable();
        stats["embed_model"] = EMBED_MODEL;
        stats["chat_model"] = CHAT_MODEL;
        res.set_content(stats.dump(), "application/json");
    });

    // ====================================================================
    // GET /api/vectors — Get all vectors (for chart)
    // ====================================================================
    svr.Get("/api/vectors", [](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(db.mtx);
        json arr = json::array();
        for (auto& v : db.vectors) {
            json vj;
            vj["id"] = v.id;
            vj["label"] = v.label;
            vj["data"] = v.data;
            vj["x"] = v.x2d;
            vj["y"] = v.y2d;
            arr.push_back(vj);
        }
        res.set_content(arr.dump(), "application/json");
    });

    // ====================================================================
    // POST /api/search — Search vectors
    // Body: { "query": [1.0, 2.0], "k": 5, "algorithm": "bruteforce", "metric": "cosine" }
    // ====================================================================
    svr.Post("/api/search", [](const httplib::Request& req, httplib::Response& res) {
        auto body = json::parse(req.body, nullptr, false);
        if (body.is_discarded() || !body.is_object() || !body.contains("query")) {
            res.status = 400;
            res.set_content(R"({"error":"Invalid JSON, need 'query' array of numbers"})", "application/json");
            return;
        }
        std::vector<float> query;
        if (!parseFloatVector(body["query"], query)) {
            res.status = 400;
            res.set_content(R"({"error":"'query' must be a non-empty array of finite numbers"})", "application/json");
            return;
        }
        int k = body.contains("k") && body["k"].is_number_integer() ? body["k"].get<int>() : 5;
        k = std::max(1, std::min(k, 10000));
        std::string algo = (body.contains("algorithm") && body["algorithm"].is_string())
            ? body["algorithm"].get<std::string>() : "bruteforce";
        if (!isValidAlgorithm(algo)) {
            res.status = 400;
            res.set_content(R"({"error":"Invalid algorithm. Use 'bruteforce', 'kdtree', or 'hnsw'"})", "application/json");
            return;
        }
        std::string metricStr = (body.contains("metric") && body["metric"].is_string())
            ? body["metric"].get<std::string>() : "euclidean";
        Metric metric = parseMetric(metricStr);

        auto result = db.search(algo, query, k, metric);
        json resp;
        resp["algorithm"] = algo;
        resp["metric"] = metricName(metric);
        resp["time_us"] = result.microseconds;
        resp["results"] = json::array();
        for (auto& sr : result.results) {
            resp["results"].push_back({
                {"id", sr.id}, {"label", sr.label}, {"distance", sr.distance},
                {"x", sr.x2d}, {"y", sr.y2d}
            });
        }
        res.set_content(resp.dump(), "application/json");
    });

    // ====================================================================
    // POST /api/insert — Insert a new vector
    // Body: { "label": "My Vector", "data": [1.0, 2.0] }
    // ====================================================================
    svr.Post("/api/insert", [](const httplib::Request& req, httplib::Response& res) {
        auto body = json::parse(req.body, nullptr, false);
        if (body.is_discarded() || !body.is_object() || !body.contains("data")) {
            res.status = 400;
            res.set_content(R"({"error":"Invalid JSON, need 'data' array"})", "application/json");
            return;
        }
        std::vector<float> data;
        if (!parseFloatVector(body["data"], data)) {
            res.status = 400;
            res.set_content(R"({"error":"'data' must be a non-empty array of finite numbers"})", "application/json");
            return;
        }
        int expectedDims = db.getVectorDims();
        if (expectedDims > 0 && (int)data.size() != expectedDims) {
            json err = {{"error", "Dimension mismatch: expected " + std::to_string(expectedDims) + " values"}};
            res.status = 400;
            res.set_content(err.dump(), "application/json");
            return;
        }
        std::string label = (body.contains("label") && body["label"].is_string())
            ? body["label"].get<std::string>() : "Untitled";
        int id = db.insertVector(label, data);
        json resp = {{"id", id}, {"label", label}, {"dimensions", data.size()}};
        res.set_content(resp.dump(), "application/json");
    });

    // ====================================================================
    // DELETE /api/delete/:id — Delete a vector
    // ====================================================================
    svr.Delete(R"(/api/delete/(\d+))", [](const httplib::Request& req, httplib::Response& res) {
        int id = std::stoi(req.matches[1]);
        bool ok = db.deleteVector(id);
        if (ok) {
            res.set_content(R"({"ok":true})", "application/json");
        } else {
            res.status = 404;
            res.set_content(R"({"error":"Vector not found"})", "application/json");
        }
    });

    // ====================================================================
    // POST /api/benchmark — Compare all algorithms
    // Body: { "query": [1.0, 2.0], "k": 5, "metric": "euclidean" }
    // ====================================================================
    svr.Post("/api/benchmark", [](const httplib::Request& req, httplib::Response& res) {
        auto body = json::parse(req.body, nullptr, false);
        std::vector<float> query = {5.0f, 5.0f};
        int k = 5;
        if (!body.is_discarded() && body.is_object()) {
            if (body.contains("query")) {
                std::vector<float> parsed;
                if (parseFloatVector(body["query"], parsed)) {
                    query = parsed;
                }
            }
            if (body.contains("k") && body["k"].is_number_integer()) {
                k = std::max(1, std::min(body["k"].get<int>(), 10000));
            }
        }

        json resp = json::array();
        std::vector<std::string> algos = {"bruteforce", "kdtree", "hnsw"};
        std::vector<std::string> metrics = {"cosine", "euclidean", "manhattan"};

        for (auto& algo : algos) {
            for (auto& met : metrics) {
                Metric m = parseMetric(met);
                auto result = db.search(algo, query, k, m);
                json entry;
                entry["algorithm"] = algo;
                entry["metric"] = met;
                entry["time_us"] = result.microseconds;
                entry["result_count"] = result.results.size();
                if (!result.results.empty()) {
                    entry["top_result"] = result.results[0].label;
                    entry["top_distance"] = result.results[0].distance;
                }
                resp.push_back(entry);
            }
        }
        res.set_content(resp.dump(), "application/json");
    });

    // ====================================================================
    // POST /api/documents (and alias /api/doc/insert) — Insert document
    // ====================================================================
    auto handleDocInsert = [](const httplib::Request& req, httplib::Response& res) {
        auto body = json::parse(req.body, nullptr, false);
        if (body.is_discarded() || !body.is_object() || !body.contains("text") || !body["text"].is_string()) {
            res.status = 400;
            res.set_content(R"({"error":"Need 'text' string field"})", "application/json");
            return;
        }
        std::string text = body["text"].get<std::string>();
        auto chunks = chunkText(text);
        if (chunks.empty()) {
            res.status = 400;
            res.set_content(R"({"error":"No chunks produced"})", "application/json");
            return;
        }

        // Embed all chunks
        bool usedOllama = false;
        auto embeddings = ollama.embed(chunks, &usedOllama);
        if (embeddings.empty()) {
            res.status = 502;
            res.set_content(R"({"error":"Embedding failed."})", "application/json");
            return;
        }

        int totalChunks = 0;
        int count = db.addDocument(text, embeddings, chunks, &totalChunks);
        json resp = {
            {"chunks_stored", count},
            {"total_chunks", totalChunks},
            {"embedding_dims", embeddings[0].size()},
            {"used_ollama", usedOllama}
        };
        res.set_content(resp.dump(), "application/json");
    };
    svr.Post("/api/documents", handleDocInsert);
    svr.Post("/api/doc/insert", handleDocInsert);

    auto handleDocAsk = [](const httplib::Request& req, httplib::Response& res) {
        auto body = json::parse(req.body, nullptr, false);
        if (body.is_discarded() || !body.is_object() || !body.contains("question") || !body["question"].is_string()) {
            res.status = 400;
            res.set_content(R"({"error":"Need 'question' string field"})", "application/json");
            return;
        }
        std::string question = body["question"].get<std::string>();

        // Step 1: Embed the question
        bool queryUsedOllama = false;
        auto queryEmb = ollama.embedSingle(question, &queryUsedOllama);
        if (queryEmb.empty()) {
            res.status = 502;
            res.set_content(R"({"error":"Failed to embed question."})",
                            "application/json");
            return;
        }

        // Step 2: Retrieve top-K chunks
        auto retrieved = db.retrieveChunks(queryEmb, RAG_TOP_K);
        if (retrieved.empty()) {
            res.status = 404;
            res.set_content(R"({"error":"No documents stored. Add documents first."})",
                            "application/json");
            return;
        }

        // Build context
        std::string context;
        json contextArr = json::array();
        for (size_t ri = 0; ri < retrieved.size(); ri++) {
            float dist = retrieved[ri].first;
            const std::string& rtext = retrieved[ri].second;
            context += rtext + "\n\n";
            json cEntry; cEntry["text"] = rtext; cEntry["distance"] = dist;
            contextArr.push_back(cEntry);
        }

        // Build prompt
        std::string systemPrompt =
            "You are a helpful assistant. Answer the user's question based ONLY on the provided context. "
            "If the context doesn't contain enough information, say so. Be concise and accurate.";

        std::string userPrompt =
            "Context:\n" + context + "\n\nQuestion: " + question;

        // Step 3: Stream chat response via SSE
        json chatReq;
        chatReq["model"] = CHAT_MODEL;
        chatReq["messages"] = json::array({
            {{"role", "system"}, {"content", systemPrompt}},
            {{"role", "user"},   {"content", userPrompt}}
        });
        chatReq["stream"] = true;

        res.set_header("Cache-Control", "no-cache");

        // First event: send retrieved context
        std::string contextEvent = "event: context\ndata: " + contextArr.dump() + "\n\n";

        res.set_chunked_content_provider("text/event-stream",
            [chatReq, contextEvent, retrieved, queryUsedOllama](size_t /*offset*/, httplib::DataSink& sink) -> bool {
                // Send context first
                sink.write(contextEvent.c_str(), contextEvent.size());

                bool streamedFromOllama = false;
                if (queryUsedOllama) {
                    httplib::Client ollamaCli = OllamaClient::makeClient(120);
                    std::string lineBuffer;

                    auto emitJsonLine = [&sink, &streamedFromOllama](const std::string& line) {
                        if (line.empty()) return;
                        auto j = json::parse(line, nullptr, false);
                        if (j.is_discarded()) return;

                        std::string content;
                        if (j.contains("message") && j["message"].is_object() &&
                            j["message"].contains("content") && j["message"]["content"].is_string()) {
                            content = j["message"]["content"].get<std::string>();
                        }
                        bool done = j.value("done", false);

                        json evt;
                        evt["content"] = content;
                        evt["done"] = done;
                        std::string sseData = "event: token\ndata: " + evt.dump() + "\n\n";
                        sink.write(sseData.c_str(), sseData.size());
                        streamedFromOllama = true;
                    };

                    std::string reqBody = chatReq.dump();
                    httplib::Request chatHttpReq;
                    chatHttpReq.method = "POST";
                    chatHttpReq.path = "/api/chat";
                    chatHttpReq.body = reqBody;
                    chatHttpReq.headers.emplace("Content-Type", "application/json");

                    chatHttpReq.content_receiver = [&lineBuffer, &emitJsonLine](const char* data, size_t len, uint64_t /*off*/, uint64_t /*total*/) -> bool {
                        lineBuffer.append(data, len);
                        size_t pos = 0;
                        while ((pos = lineBuffer.find('\n')) != std::string::npos) {
                            std::string line = lineBuffer.substr(0, pos);
                            lineBuffer.erase(0, pos + 1);
                            if (!line.empty() && line.back() == '\r') line.pop_back();
                            emitJsonLine(line);
                        }
                        return true;
                    };

                    ollamaCli.send(chatHttpReq);
                    if (!lineBuffer.empty()) {
                        if (lineBuffer.back() == '\r') lineBuffer.pop_back();
                        emitJsonLine(lineBuffer);
                    }
                }

                if (!streamedFromOllama) {
                    // Fallback streaming answer from retrieved context (preserving newlines)
                    std::string reply = "Based on the retrieved context chunks:\n\n";
                    for (size_t ri = 0; ri < retrieved.size(); ri++) {
                        reply += "[" + std::to_string(ri + 1) + "] \"" + retrieved[ri].second + "\"\n\n";
                    }
                    reply += "[System Note: Ollama is currently offline. To use local LLM generation with llama3.2, start Ollama locally (`ollama run llama3.2`). Context retrieval is working 100% locally.]";

                    size_t i = 0;
                    while (i < reply.size()) {
                        size_t j = i;
                        if (reply[i] == '\n') {
                            while (j < reply.size() && reply[j] == '\n') j++;
                        } else {
                            while (j < reply.size() && reply[j] != '\n' && reply[j] != ' ') j++;
                            while (j < reply.size() && reply[j] == ' ') j++;
                        }
                        json evt;
                        evt["content"] = reply.substr(i, j - i);
                        evt["done"] = false;
                        std::string sseData = "event: token\ndata: " + evt.dump() + "\n\n";
                        sink.write(sseData.c_str(), sseData.size());
                        i = j;
                    }
                    json evtEnd;
                    evtEnd["content"] = "";
                    evtEnd["done"] = true;
                    std::string sseEnd = "event: token\ndata: " + evtEnd.dump() + "\n\n";
                    sink.write(sseEnd.c_str(), sseEnd.size());
                }

                // Final event
                std::string doneEvt = "event: done\ndata: {}\n\n";
                sink.write(doneEvt.c_str(), doneEvt.size());
                sink.done();
                return false;
            }
        );
    };
    svr.Post("/api/ask", handleDocAsk);
    svr.Post("/api/doc/ask", handleDocAsk);
}

// ============================================================================
// Main
// ============================================================================
int main() {
    std::cout.setf(std::ios::unitbuf);
    std::cout << R"(
  _    __          __                ____  ____
 | |  / /__  _____/ /_____  _____  / __ \/ __ )
 | | / / _ \/ ___/ __/ __ \/ ___/ / / / / __  |
 | |/ /  __/ /__/ /_/ /_/ / /    / /_/ / /_/ /
 |___/\___/\___/\__/\____/_/    /_____/_____/
    )" << "\n";
    std::cout << "  Local Vector Database Demo\n";
    std::cout << "  =========================\n\n";

    // Load demo data
    db.loadDemoVectors();
    std::cout << "[+] Loaded " << db.vectors.size() << " demo vectors\n";
    std::cout << "[+] Built KD-Tree and HNSW indices\n";

    // Check Ollama
    if (ollama.isAvailable()) {
        std::cout << "[+] Ollama is available at " << OLLAMA_HOST << ":" << OLLAMA_PORT << "\n";
        std::cout << "    Embed model: " << EMBED_MODEL << "\n";
        std::cout << "    Chat model:  " << CHAT_MODEL << "\n";
    } else {
        std::cout << "[!] Ollama not detected at " << OLLAMA_HOST << ":" << OLLAMA_PORT << "\n";
        std::cout << "    Vector search will work, but RAG features require Ollama.\n";
        std::cout << "    Install Ollama and run: ollama pull nomic-embed-text && ollama pull llama3.2\n";
    }

    // Start server
    httplib::Server svr;
    setupRoutes(svr);

    std::cout << "\n[*] Starting server on http://localhost:" << SERVER_PORT << "\n";
    std::cout << "[*] Open your browser to http://localhost:" << SERVER_PORT << "\n";
    std::cout << "[*] Press Ctrl+C to stop\n\n";

    if (!svr.listen("0.0.0.0", SERVER_PORT)) {
        std::cerr << "[ERROR] Failed to start server on port " << SERVER_PORT << "\n";
        return 1;
    }
    return 0;
}
