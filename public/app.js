/*
 * VectorDB — Client-side Application Logic
 * ==========================================
 * Handles: chart rendering (Chart.js), REST calls, SSE streaming, tab switching.
 */

// ============================================================================
// State
// ============================================================================
const state = {
    vectors: [],
    searchResults: {},   // { bruteforce: {}, kdtree: {}, hnsw: {} }
    queryPoint: null,
    chart: null,
    ollamaAvailable: false,
    isStreaming: false,
};

// ============================================================================
// API Helpers
// ============================================================================
const API = {
    async request(path, options = {}) {
        const res = await fetch(path, options);
        const text = await res.text();
        let data = null;
        try {
            data = text ? JSON.parse(text) : null;
        } catch (_) {
            data = null;
        }
        if (!res.ok) {
            const msg = (data && data.error) ? data.error : `Request failed (HTTP ${res.status})`;
            throw new Error(msg);
        }
        return data;
    },
    get(path) {
        return this.request(path);
    },
    post(path, data) {
        return this.request(path, {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify(data),
        });
    },
    del(path) {
        return this.request(path, { method: 'DELETE' });
    },
};

// ============================================================================
// Initialization
// ============================================================================
document.addEventListener('DOMContentLoaded', async () => {
    setupTabs();
    await loadStats();
    await loadVectors();
    initChart();
    renderVectors();
});

// ============================================================================
// Tab Switching
// ============================================================================
function setupTabs() {
    document.querySelectorAll('.tab-btn').forEach(btn => {
        btn.addEventListener('click', () => {
            const tab = btn.dataset.tab;
            document.querySelectorAll('.tab-btn').forEach(b => b.classList.remove('active'));
            document.querySelectorAll('.tab-content').forEach(c => c.classList.remove('active'));
            btn.classList.add('active');
            document.getElementById(`tab-${tab}`).classList.add('active');
        });
    });
}

// ============================================================================
// Stats
// ============================================================================
async function loadStats() {
    try {
        const stats = await API.get('/api/stats');
        document.getElementById('stat-vectors').textContent = stats.vector_count;
        document.getElementById('stat-docs').textContent = stats.document_chunks;

        const ollamaChip = document.getElementById('stat-ollama');
        if (stats.ollama_available) {
            ollamaChip.classList.add('online');
            ollamaChip.classList.remove('offline');
            ollamaChip.querySelector('.value').textContent = 'Online';
            state.ollamaAvailable = true;
        } else {
            ollamaChip.classList.add('offline');
            ollamaChip.classList.remove('online');
            ollamaChip.querySelector('.value').textContent = 'Offline';
            state.ollamaAvailable = false;
        }
    } catch (e) {
        console.error('Failed to load stats:', e);
    }
}

// ============================================================================
// Load Vectors (for chart)
// ============================================================================
async function loadVectors() {
    try {
        state.vectors = await API.get('/api/vectors');
    } catch (e) {
        console.error('Failed to load vectors:', e);
    }
}

// ============================================================================
// Chart (Chart.js Scatter)
// ============================================================================
function getClusterColor(index, total) {
    // Assign cluster by spatial grouping
    const v = state.vectors[index];
    if (v.x < 3.5 && v.y < 3.5) return { bg: 'rgba(16, 185, 129, 0.6)', border: '#10b981' }; // Nature
    if (v.x > 6.0 && v.y > 6.0) return { bg: 'rgba(124, 58, 237, 0.6)', border: '#7c3aed' }; // Tech
    return { bg: 'rgba(245, 158, 11, 0.6)', border: '#f59e0b' }; // Music
}

function initChart() {
    if (typeof Chart === 'undefined') {
        const container = document.querySelector('.chart-container');
        if (container) {
            container.innerHTML = '<div class="result-empty">Chart.js could not load (offline or CDN blocked). Search, benchmark, and RAG still work normally.</div>';
        }
        return;
    }
    const ctx = document.getElementById('scatter-chart').getContext('2d');

    state.chart = new Chart(ctx, {
        type: 'scatter',
        data: {
            datasets: []
        },
        options: {
            responsive: true,
            maintainAspectRatio: false,
            animation: { duration: 600, easing: 'easeOutQuart' },
            plugins: {
                legend: { display: false },
                tooltip: {
                    backgroundColor: 'rgba(13, 13, 20, 0.95)',
                    titleFont: { family: 'Inter', size: 13, weight: 600 },
                    bodyFont: { family: 'JetBrains Mono', size: 11 },
                    borderColor: 'rgba(124, 58, 237, 0.3)',
                    borderWidth: 1,
                    cornerRadius: 8,
                    padding: 10,
                    callbacks: {
                        label(ctx) {
                            const p = ctx.raw;
                            return `${p.label}  (${p.x.toFixed(1)}, ${p.y.toFixed(1)})`;
                        }
                    }
                }
            },
            scales: {
                x: {
                    title: { display: true, text: 'X', color: '#555570', font: { family: 'Inter', size: 12 } },
                    grid: { color: 'rgba(255,255,255,0.04)' },
                    ticks: { color: '#555570', font: { family: 'JetBrains Mono', size: 10 } },
                    min: 0, max: 10,
                },
                y: {
                    title: { display: true, text: 'Y', color: '#555570', font: { family: 'Inter', size: 12 } },
                    grid: { color: 'rgba(255,255,255,0.04)' },
                    ticks: { color: '#555570', font: { family: 'JetBrains Mono', size: 10 } },
                    min: 0, max: 10,
                }
            },
            onClick(e, elements) {
                const canvasPos = Chart.helpers.getRelativePosition(e, state.chart);
                const x = state.chart.scales.x.getValueForPixel(canvasPos.x);
                const y = state.chart.scales.y.getValueForPixel(canvasPos.y);
                document.getElementById('query-vector').value = `${x.toFixed(2)}, ${y.toFixed(2)}`;
                state.queryPoint = { x, y };
            }
        }
    });
}

function renderVectors(results = null) {
    if (!state.chart) return;
    const datasets = [];

    // Group vectors by cluster
    const clusters = { tech: [], nature: [], music: [] };
    state.vectors.forEach(v => {
        const pt = { x: v.x, y: v.y, label: v.label, id: v.id };
        if (v.x > 6.0 && v.y > 6.0) clusters.tech.push(pt);
        else if (v.x < 3.5 && v.y < 3.5) clusters.nature.push(pt);
        else clusters.music.push(pt);
    });

    datasets.push({
        label: 'Technology',
        data: clusters.tech,
        backgroundColor: 'rgba(124, 58, 237, 0.5)',
        borderColor: '#7c3aed',
        borderWidth: 2,
        pointRadius: 7,
        pointHoverRadius: 10,
    });
    datasets.push({
        label: 'Nature',
        data: clusters.nature,
        backgroundColor: 'rgba(16, 185, 129, 0.5)',
        borderColor: '#10b981',
        borderWidth: 2,
        pointRadius: 7,
        pointHoverRadius: 10,
    });
    datasets.push({
        label: 'Music',
        data: clusters.music,
        backgroundColor: 'rgba(245, 158, 11, 0.5)',
        borderColor: '#f59e0b',
        borderWidth: 2,
        pointRadius: 7,
        pointHoverRadius: 10,
    });

    // Highlight search results
    if (results) {
        const highlighted = [];
        const ids = new Set();
        Object.values(results).forEach(r => {
            if (r && r.results) {
                r.results.forEach(sr => {
                    if (!ids.has(sr.id)) {
                        ids.add(sr.id);
                        highlighted.push({ x: sr.x, y: sr.y, label: sr.label, id: sr.id });
                    }
                });
            }
        });
        if (highlighted.length > 0) {
            datasets.push({
                label: 'Results',
                data: highlighted,
                backgroundColor: 'rgba(236, 72, 153, 0.7)',
                borderColor: '#ec4899',
                borderWidth: 3,
                pointRadius: 10,
                pointHoverRadius: 13,
                pointStyle: 'star',
            });
        }
    }

    // Query point
    if (state.queryPoint) {
        datasets.push({
            label: 'Query',
            data: [{ x: state.queryPoint.x, y: state.queryPoint.y, label: 'Query' }],
            backgroundColor: 'rgba(239, 68, 68, 0.8)',
            borderColor: '#ef4444',
            borderWidth: 3,
            pointRadius: 12,
            pointHoverRadius: 14,
            pointStyle: 'crossRot',
        });
    }

    state.chart.data.datasets = datasets;
    state.chart.update();
}

// ============================================================================
// Search
// ============================================================================
async function runSearch() {
    const queryStr = document.getElementById('query-vector').value.trim();
    if (!queryStr) return showStatus('search-status', 'Enter a query vector (e.g., 5.0, 5.0)', 'error');

    const query = queryStr.split(',').map(s => parseFloat(s.trim())).filter(n => !isNaN(n));
    if (query.length < 2) return showStatus('search-status', 'Need at least 2 numbers', 'error');

    state.queryPoint = { x: query[0], y: query[1] };
    const metric = document.getElementById('metric-select').value;
    const k = parseInt(document.getElementById('k-input').value) || 5;

    // Which algorithms are checked?
    const algos = [];
    document.querySelectorAll('.algo-check:checked').forEach(cb => algos.push(cb.value));
    if (algos.length === 0) return showStatus('search-status', 'Select at least one algorithm', 'error');

    showStatus('search-status', 'Searching...', 'info');
    state.searchResults = {};

    try {
        const promises = algos.map(algo =>
            API.post('/api/search', { query, k, algorithm: algo, metric })
        );
        const responses = await Promise.all(promises);
        responses.forEach(r => { state.searchResults[r.algorithm] = r; });

        renderResults(algos);
        renderVectors(state.searchResults);
        showStatus('search-status', `Search complete — ${algos.length} algorithm(s)`, 'success');
    } catch (e) {
        showStatus('search-status', 'Search failed: ' + e.message, 'error');
    }
}

function renderResults(algos) {
    const container = document.getElementById('results-grid');
    container.innerHTML = '';

    const allAlgos = ['bruteforce', 'kdtree', 'hnsw'];
    const algoLabels = { bruteforce: 'Brute Force', kdtree: 'KD-Tree', hnsw: 'HNSW' };
    const algoClasses = { bruteforce: 'bruteforce', kdtree: 'kdtree', hnsw: 'hnsw' };

    allAlgos.forEach(algo => {
        const col = document.createElement('div');
        col.className = 'result-column';

        const r = state.searchResults[algo];
        if (!r) {
            col.innerHTML = `
                <div class="result-column-header">
                    <span class="algo-name ${algoClasses[algo]}">${algoLabels[algo]}</span>
                    <span class="algo-time">—</span>
                </div>
                <div class="result-empty">Not selected</div>
            `;
        } else {
            let rows = r.results.map((sr, i) => `
                <div class="result-item">
                    <span class="result-rank">#${i + 1}</span>
                    <span class="result-label">${escapeHtml(sr.label)}</span>
                    <span class="result-distance">${sr.distance.toFixed(4)}</span>
                </div>
            `).join('');

            col.innerHTML = `
                <div class="result-column-header">
                    <span class="algo-name ${algoClasses[algo]}">${algoLabels[algo]}</span>
                    <span class="algo-time">${r.time_us.toFixed(0)} µs</span>
                </div>
                ${rows || '<div class="result-empty">No results</div>'}
            `;
        }
        container.appendChild(col);
    });
}

// ============================================================================
// Benchmark
// ============================================================================
async function runBenchmark() {
    const queryStr = document.getElementById('query-vector').value.trim();
    if (!queryStr) return showStatus('search-status', 'Enter a query vector first', 'error');

    const query = queryStr.split(',').map(s => parseFloat(s.trim())).filter(n => !isNaN(n));
    if (query.length < 2) return showStatus('search-status', 'Need at least 2 numbers', 'error');

    const k = parseInt(document.getElementById('k-input').value) || 5;
    showStatus('search-status', 'Running benchmark...', 'info');

    try {
        const data = await API.post('/api/benchmark', { query, k });
        renderBenchmark(data);
        showStatus('search-status', 'Benchmark complete — 9 combinations tested', 'success');
    } catch (e) {
        showStatus('search-status', 'Benchmark failed: ' + e.message, 'error');
    }
}

function renderBenchmark(data) {
    const container = document.getElementById('results-grid');
    container.innerHTML = `
        <div style="grid-column: 1 / -1;">
            <table class="benchmark-table">
                <thead>
                    <tr>
                        <th>Algorithm</th>
                        <th>Metric</th>
                        <th>Time</th>
                        <th>Top Result</th>
                        <th>Distance</th>
                    </tr>
                </thead>
                <tbody>
                    ${data.map(r => `
                        <tr>
                            <td><strong>${r.algorithm}</strong></td>
                            <td>${r.metric}</td>
                            <td><span class="time-value">${r.time_us.toFixed(0)} µs</span></td>
                            <td>${r.top_result ? escapeHtml(r.top_result) : '—'}</td>
                            <td style="font-family: 'JetBrains Mono', monospace; font-size: 0.82rem;">
                                ${r.top_distance !== undefined ? r.top_distance.toFixed(4) : '—'}
                            </td>
                        </tr>
                    `).join('')}
                </tbody>
            </table>
        </div>
    `;
}

// ============================================================================
// Insert / Delete Vectors
// ============================================================================
async function insertVector() {
    const label = document.getElementById('insert-label').value.trim();
    const dataStr = document.getElementById('insert-data').value.trim();
    if (!label || !dataStr) return showStatus('insert-status', 'Need both label and data', 'error');

    const data = dataStr.split(',').map(s => parseFloat(s.trim())).filter(n => !isNaN(n));
    if (data.length < 2) return showStatus('insert-status', 'Need at least 2 dimensions', 'error');

    try {
        const res = await API.post('/api/insert', { label, data });
        showStatus('insert-status', `Inserted "${label}" (ID: ${res.id})`, 'success');
        await loadVectors();
        await loadStats();
        renderVectors();
        document.getElementById('insert-label').value = '';
        document.getElementById('insert-data').value = '';
    } catch (e) {
        showStatus('insert-status', 'Insert failed: ' + e.message, 'error');
    }
}

async function deleteVector() {
    const id = parseInt(document.getElementById('delete-id').value);
    if (isNaN(id)) return showStatus('insert-status', 'Enter a valid ID', 'error');

    try {
        await API.del(`/api/delete/${id}`);
        showStatus('insert-status', `Deleted vector #${id}`, 'success');
        await loadVectors();
        await loadStats();
        renderVectors();
        document.getElementById('delete-id').value = '';
    } catch (e) {
        showStatus('insert-status', 'Delete failed: ' + e.message, 'error');
    }
}

// ============================================================================
// Documents (RAG)
// ============================================================================
async function embedDocument() {
    const text = document.getElementById('doc-text').value.trim();
    if (!text) return showStatus('doc-status', 'Paste some text first', 'error');
    if (text.length < 20) return showStatus('doc-status', 'Text too short', 'error');

    const btn = document.getElementById('embed-btn');
    btn.disabled = true;
    btn.innerHTML = '<span class="spinner"></span> Embedding...';
    showStatus('doc-status', 'Sending to Ollama for embedding...', 'info');

    try {
        const res = await API.post('/api/documents', { text });
        const mode = res.used_ollama ? 'Ollama' : 'local fallback';
        showStatus('doc-status', `Stored ${res.chunks_stored} chunks (${res.embedding_dims}D ${mode} embeddings). Total: ${res.total_chunks}`, 'success');
        await loadStats();
    } catch (e) {
        showStatus('doc-status', `Embedding failed: ${e.message}`, 'error');
    } finally {
        btn.disabled = false;
        btn.innerHTML = '📦 Embed & Store';
    }
}

async function askQuestion() {
    const question = document.getElementById('rag-question').value.trim();
    if (!question) return showStatus('rag-status', 'Enter a question', 'error');
    if (state.isStreaming) return;

    state.isStreaming = true;
    const answerEl = document.getElementById('answer-area');
    const contextEl = document.getElementById('context-panel');
    answerEl.innerHTML = '<span class="cursor-blink"></span>';
    contextEl.innerHTML = '<div class="result-empty">Loading...</div>';

    const askBtn = document.getElementById('ask-btn');
    askBtn.disabled = true;
    askBtn.innerHTML = '<span class="spinner"></span> Thinking...';

    try {
        const response = await fetch('/api/ask', {
            method: 'POST',
            headers: { 'Content-Type': 'application/json' },
            body: JSON.stringify({ question }),
        });

        if (!response.ok) {
            const err = await response.json();
            throw new Error(err.error || 'Request failed');
        }

        const reader = response.body.getReader();
        const decoder = new TextDecoder();
        let buffer = '';
        let answerText = '';

        while (true) {
            const { done, value } = await reader.read();
            if (done) break;

            buffer += decoder.decode(value, { stream: true });

            // Parse SSE events from buffer
            const events = buffer.split('\n\n');
            buffer = events.pop(); // keep incomplete event in buffer

            for (const eventStr of events) {
                if (!eventStr.trim()) continue;
                const lines = eventStr.split('\n');
                let eventType = '';
                let eventData = '';

                for (const rawLine of lines) {
                    const line = rawLine.replace(/\r$/, '');
                    if (line.startsWith('event: ')) eventType = line.slice(7);
                    else if (line.startsWith('data: ')) eventData = line.slice(6);
                }

                if (eventType === 'context') {
                    const ctx = JSON.parse(eventData);
                    renderContext(ctx);
                } else if (eventType === 'token') {
                    const tok = JSON.parse(eventData);
                    if (tok.content) {
                        answerText += tok.content;
                        answerEl.textContent = answerText;
                        // Auto-scroll
                        answerEl.scrollTop = answerEl.scrollHeight;
                    }
                    if (tok.done) {
                        // Remove cursor
                    }
                } else if (eventType === 'done') {
                    // Stream complete
                }
            }
        }

        if (!answerText) {
            answerEl.textContent = '(No response received)';
        }
        showStatus('rag-status', 'Answer complete', 'success');
    } catch (e) {
        answerEl.textContent = '';
        showStatus('rag-status', 'Error: ' + e.message, 'error');
    } finally {
        state.isStreaming = false;
        askBtn.disabled = false;
        askBtn.innerHTML = '💬 Ask';
    }
}

function renderContext(chunks) {
    const el = document.getElementById('context-panel');
    if (!chunks || chunks.length === 0) {
        el.innerHTML = '<div class="result-empty">No relevant chunks found</div>';
        return;
    }
    el.innerHTML = chunks.map((c, i) => `
        <div class="context-chunk">
            <div class="chunk-header">
                <span>Chunk #${i + 1}</span>
                <span class="chunk-score">similarity: ${(1 - c.distance).toFixed(3)}</span>
            </div>
            <div class="chunk-text">${escapeHtml(c.text)}</div>
        </div>
    `).join('');
}

// ============================================================================
// Utilities
// ============================================================================
function showStatus(id, message, type) {
    const el = document.getElementById(id);
    if (!el) return;
    el.textContent = message;
    el.className = `status-msg show ${type}`;
    // Auto-hide after 8 seconds for success/info
    if (type !== 'error') {
        setTimeout(() => { el.classList.remove('show'); }, 8000);
    }
}

function escapeHtml(text) {
    const div = document.createElement('div');
    div.textContent = text;
    return div.innerHTML;
}

// Algorithm checkbox styling
document.addEventListener('change', (e) => {
    if (e.target.classList.contains('algo-check')) {
        const label = e.target.closest('.algo-checkbox');
        if (label) {
            label.classList.toggle('checked', e.target.checked);
        }
    }
});
