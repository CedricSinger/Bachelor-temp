// Zugriff auf die Server-API

// POST mit JSON (Validierungsfehler kommen als ok:false)
async function apiRoute(body) {
    const res = await fetch('/api/route', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify(body),
    });
    const data = await res.json();
    if (!res.ok) throw new Error(data.error || `HTTP ${res.status}`);
    return data;
}

// POIs eines Filters im Rechteck
async function apiPois(filter, bbox) {
    const b = `${bbox.latMin},${bbox.lngMin},${bbox.latMax},${bbox.lngMax}`;
    const res = await fetch(`/api/pois?filter=${encodeURIComponent(filter)}&bbox=${b}`);
    const data = await res.json();
    if (!res.ok) throw new Error(data.error || `HTTP ${res.status}`);
    return data;
}

// Kopfdaten des Datensatzes
async function apiInfo() {
    const res = await fetch('/api/info');
    return res.json();
}

// Text für innerHTML unschädlich machen
function escapeHtml(s) {
    return String(s).replace(/[&<>"']/g, c => (
        { '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]
    ));
}

// Fehler und Hinweise als Text
function routeMessages(data) {
    const parts = [];
    (data.errors || []).forEach(e => parts.push('Fehler: ' + e));
    (data.warnings || []).forEach(w => parts.push('Hinweis: ' + w));
    return parts.join(' · ');
}
