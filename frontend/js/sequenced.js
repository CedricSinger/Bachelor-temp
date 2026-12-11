// Route mit Zwischenstopps in fester oder freier Reihenfolge

const SEQ_COLORS = ['#2563eb', '#16a34a', '#db2777', '#ea580c', '#7c3aed', '#0891b2', '#ca8a04'];

// Voreinstellungen: Anzeigename -> Tag-Filter
const SEQ_PRESETS = [
    { label: 'Tankstelle',  filter: 'amenity=fuel' },
    { label: 'Ladesäule',   filter: 'amenity=charging_station' },
    { label: 'Bäckerei',    filter: 'shop=bakery' },
    { label: 'Supermarkt',  filter: 'shop=supermarket' },
    { label: 'Geldautomat', filter: 'amenity=atm' },
    { label: 'Bank',        filter: 'amenity=bank' },
    { label: 'Apotheke',    filter: 'amenity=pharmacy' },
    { label: 'Briefkasten', filter: 'amenity=post_box' },
    { label: 'Post',        filter: 'amenity=post_office' },
    { label: 'Restaurant',  filter: 'amenity=restaurant' },
];

let seqLayer = null;
let seqMarkers = [];

// Stopp k bekommt Farbe des Abschnitts der an ihm beginnt
function legColor(i) { return SEQ_COLORS[i % SEQ_COLORS.length]; }

// Eingabe -> Filter (Voreinstellung oder roher Tag-Filter)
function resolveStop(val) {
    const v = (val || '').trim();
    if (!v) return null;
    const preset = SEQ_PRESETS.find(p => p.label.toLowerCase() === v.toLowerCase());
    if (preset) return { filter: preset.filter, label: preset.label };
    const byFilter = SEQ_PRESETS.find(p => p.filter === v);
    return { filter: v, label: byFilter ? byFilter.label : v };
}

function renumberSeqRows() {
    document.querySelectorAll('#seq-list .seq-row').forEach((row, i) => {
        row.querySelector('.seq-index').textContent = i + 1;
        row.querySelector('.seq-index').style.background = legColor(i + 1);
    });
}

// Neue Listenzeile
function addSeqRow(value = '') {
    const list = document.getElementById('seq-list');
    const row = document.createElement('div');
    row.className = 'seq-row';
    row.innerHTML = `
        <span class="seq-index"></span>
        <input type="text" class="seq-cat" list="seq-presets" placeholder="Kategorie oder Tag-Filter" />
        <button class="btn-icon btn-remove" title="Entfernen">×</button>`;
    row.querySelector('.seq-cat').value = value;
    row.querySelector('.btn-remove').addEventListener('click', () => {
        row.remove();
        if (document.querySelectorAll('#seq-list .seq-row').length === 0) addSeqRow();
        renumberSeqRows();
    });
    list.appendChild(row);
    renumberSeqRows();
}

function clearSequenced() {
    if (seqLayer) { map.removeLayer(seqLayer); seqLayer = null; }
    seqMarkers.forEach(m => map.removeLayer(m));
    seqMarkers = [];
    document.getElementById('seq-status').textContent = '';
    document.getElementById('seq-profile').innerHTML = '';
}

// "stop3" -> 2
function stopIndex(id) {
    const m = /^stop(\d+)$/.exec(id || '');
    return m ? parseInt(m[1], 10) - 1 : -1;
}

function visitLabel(v, resolved) {
    const r = resolved[stopIndex(v.stop_id)];
    return r ? r.label : v.filter;
}

// Messwert-Tabele
function renderProfile(data, resolved) {
    const fmtInt = n => (n || 0).toLocaleString('de-DE');
    const st = data.stats || {};
    const r2 = x => (Math.round((x || 0) * 100) / 100);
    let html = `
        <div class="prof-title">Messwerte</div>
        <table class="prof-table"><tbody>
            <tr><td>Verfahren</td><td class="num">${escapeHtml(st.method || '')}</td></tr>
            <tr><td>optimiert nach</td><td class="num">${st.metric === 'distance' ? 'Strecke' : 'Fahrzeit'}</td></tr>
            <tr><td>Vorbereitung (Snapping, Filter, Regeln)</td><td class="num">${r2(st.prepare_ms)} ms</td></tr>
            <tr><td>Suche</td><td class="num">${r2(st.route_ms)} ms</td></tr>
            <tr><td>gesettlete Zustände (Pops)</td><td class="num">${fmtInt(st.pops)}</td></tr>
            <tr><td>betrachtete Kanten</td><td class="num">${fmtInt(st.relaxed)}</td></tr>
            <tr><td>gerechnete Reihenfolgen</td><td class="num">${fmtInt(st.orders)}${st.fixed_order ? ' (fest)' : ''}</td></tr>
            <tr><td>Dijkstra-Phasen${st.order_strategy === 'subset' ? ' / Zustände' : ''}</td><td class="num">${fmtInt(st.phases)}${st.order_strategy === 'subset' ? ' / ' + fmtInt(st.states) : ''}</td></tr>
            <tr><td>Runden / letzte Schranke D′</td><td class="num">${st.rounds}${st.final_cap_s != null ? ' / ' + Math.round(st.final_cap_s) + ' s' : ''}${st.final_cap_km != null ? ' / ' + Math.round(st.final_cap_km) + ' km' : ''}</td></tr>
        </tbody></table>`;
    if (Array.isArray(data.visits) && data.visits.length) {
        const rows = data.visits.map((v, i) => {
            const name = v.poi && v.poi.tags ? (v.poi.tags.name || v.poi.tags.brand || '(ohne Name)') : '–';
            // Position in der Fahrt, in Klammern Listenzeile
            const row = stopIndex(v.stop_id);
            const moved = row >= 0 && row !== i ? ` <span class="hint">(Zeile ${row + 1})</span>` : '';
            return `<tr><td>${i + 1}. ${escapeHtml(visitLabel(v, resolved))}${moved}</td><td>${escapeHtml(name)}</td><td class="num">${formatDuration(v.arrival_s)}</td></tr>`;
        }).join('');
        html += `<div class="prof-title">Stopps</div>
            <table class="prof-table"><thead><tr><th>Stopp</th><th>POI</th><th class="num">Ankunft</th></tr></thead>
            <tbody>${rows}</tbody></table>`;
    }
    document.getElementById('seq-profile').innerHTML = html;
}

async function calculateSequencedRoute() {
    const start = getStartCoords();
    const end = getEndCoords();
    if (!start || !end) { alert('Bitte Start und Ziel setzen.'); return; }

    const resolved = Array.from(document.querySelectorAll('#seq-list .seq-cat'))
        .map(i => resolveStop(i.value)).filter(x => x);
    if (resolved.length === 0) { alert('Bitte mindestens einen Stopp angeben.'); return; }

    const body = {
        start: [start.lat, start.lng],
        target: [end.lat, end.lng],
        stops: resolved.map((r, i) => ({ id: `stop${i + 1}`, filter: r.filter })),
        rules: document.getElementById('seq-order').value,
        metric: selectedMetric(),
        method: document.getElementById('seq-method').value +
            (document.getElementById('seq-strategy').value === 'enum' ? '' : '+' + document.getElementById('seq-strategy').value),
    };
    const dStart = parseFloat(document.getElementById('seq-dstart').value);
    if (body.metric === 'time') body.d_start_s = dStart || 600;
    else body.d_start_km = dStart || 10;

    const btn = document.getElementById('btn-sequenced');
    btn.disabled = true;
    btn.textContent = 'Berechne…';
    const status = document.getElementById('seq-status');
    status.textContent = '';
    try {
        const data = await apiRoute(body);
        clearSequenced();
        clearRoute();
        const msgs = routeMessages(data);
        if (!data.ok || !data.found) {
            status.textContent = msgs || 'Keine Route gefunden.';
            return;
        }
        seqLayer = L.geoJSON(data.legs, {
            style: f => ({ color: legColor(f.properties.leg), weight: 5, opacity: 0.85 }),
            onEachFeature: (f, layer) => layer.bindTooltip(`Abschnitt ${f.properties.leg + 1}: ${formatDuration(f.properties.time_s)}`),
        }).addTo(map);
        showSnapPoints(data);

        // Marker je Stopp am gewählten POI
        (data.visits || []).forEach((v, i) => {
            const poi = v.poi;
            const ll = poi ? L.latLng(poi.lat, poi.lon) : L.latLng(v.node[0], v.node[1]);
            const m = L.marker(ll, { icon: createIcon(legColor(i + 1)) }).addTo(map);
            const label = visitLabel(v, resolved);
            const tags = poi ? Object.entries(poi.tags).map(([k, val]) =>
                `<span style="color:#6b7280">${escapeHtml(k)}</span> = ${escapeHtml(val)}`).join('<br>') : '';
            m.bindPopup(`<div class="poi-popup">
                    <div class="poi-popup-type">${i + 1}. ${escapeHtml(label)} · Ankunft ${formatDuration(v.arrival_s)}</div>
                    <div class="poi-popup-name">${escapeHtml(poi && poi.tags.name ? poi.tags.name : '(ohne Name)')}</div>
                    <div class="poi-popup-tags">${tags}</div>
                    ${poi ? `<div class="hint">OSM-Knoten ${poi.osm_id}, ${Math.round(poi.snap_m)} m von der Straße</div>` : ''}
                </div>`);
            seqMarkers.push(m);
        });

        if (seqLayer.getBounds().isValid()) map.fitBounds(seqLayer.getBounds(), { padding: [60, 60] });
        showRouteInfo(data.time_s, data.length_km);
        const orderTxt = data.stats.fixed_order ? '' :
            ' · Reihenfolge: ' + (data.visits || []).map(v => visitLabel(v, resolved)).join(' → ');
        status.textContent = `Fahrzeit ${formatDuration(data.time_s)} · ${formatKm(data.length_km)} · ` +
            `${Math.round(data.stats.route_ms)} ms` + orderTxt + (msgs ? ' · ' + msgs : '');
        renderProfile(data, resolved);
    } catch (err) {
        console.error(err);
        status.textContent = 'Fehler: ' + err.message;
    } finally {
        btn.disabled = false;
        btn.textContent = 'Route mit Stopps';
    }
}

// Initialisierung beim Laden
(function initSequenced() {
    const dl = document.getElementById('seq-presets');
    SEQ_PRESETS.forEach(p => {
        const opt = document.createElement('option');
        opt.value = p.label;
        opt.label = p.filter;
        dl.appendChild(opt);
    });
    addSeqRow('Tankstelle');
    addSeqRow('Bäckerei');
    document.getElementById('btn-seq-add').addEventListener('click', () => addSeqRow());
    document.getElementById('btn-sequenced').addEventListener('click', calculateSequencedRoute);
    document.getElementById('btn-clear-sequenced').addEventListener('click', clearSequenced);
})();
