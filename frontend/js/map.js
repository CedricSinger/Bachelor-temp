// Karte, Start-/Ziel-Marker, gemeinsame Hilfsfunktionen

// Zoomknopf oben rechts (sonst unter dem Panel)
const map = L.map('map', { zoomControl: false }).setView([48.74595, 9.10535], 12);

L.control.zoom({ position: 'topright' }).addTo(map);

L.tileLayer('https://{s}.tile.openstreetmap.org/{z}/{x}/{y}.png', {
    attribution: '&copy; <a href="https://www.openstreetmap.org/copyright">OpenStreetMap</a>',
    maxZoom: 19
}).addTo(map);

// Runder farbiger Marker
function createIcon(color) {
    return L.divIcon({
        className: '',
        html: `<div style="
            width:22px;height:22px;
            background:${color};
            border:3px solid white;
            border-radius:50%;
            box-shadow:0 2px 6px rgba(0,0,0,0.35);
        "></div>`,
        iconSize: [22, 22],
        iconAnchor: [11, 11]
    });
}

const startIcon = createIcon('#22c55e');
const endIcon   = createIcon('#ef4444');

// Zustand der Seite
let startMarker = null;
let endMarker   = null;
let routeLayer  = null;   // einfache Route
let snapLayer   = null;   // Lotfußpunkte von Start und Ziel
let placingMode = null;   // null | 'start' | 'end'

// Setzmodus: nächster Kartenklick setzt Start bzw. Ziel
function setPlacingMode(mode) {
    placingMode = mode;
    document.getElementById('map').classList.toggle('placing-mode', mode !== null);
    document.getElementById('btn-place-start').classList.toggle('active', mode === 'start');
    document.getElementById('btn-place-end').classList.toggle('active', mode === 'end');
}

// Nach Änderung von Start oder Ziel
function onMarkerMoved() {
    clearRoute();
    if (typeof clearSequenced === 'function') clearSequenced();
    updateInputs();
}

function setStartMarker(latlng) {
    if (startMarker) map.removeLayer(startMarker);
    startMarker = L.marker(latlng, { icon: startIcon, draggable: true }).addTo(map);
    startMarker.on('dragend', onMarkerMoved);
    onMarkerMoved();
}

function setEndMarker(latlng) {
    if (endMarker) map.removeLayer(endMarker);
    endMarker = L.marker(latlng, { icon: endIcon, draggable: true }).addTo(map);
    endMarker.on('dragend', onMarkerMoved);
    onMarkerMoved();
}

function getStartCoords() { return startMarker ? startMarker.getLatLng() : null; }
function getEndCoords()   { return endMarker   ? endMarker.getLatLng()   : null; }

// Eingabefelder mit Markerkoordinaten füllen
function updateInputs() {
    if (startMarker) {
        const ll = startMarker.getLatLng();
        document.getElementById('input-start').value = `${ll.lat.toFixed(5)}, ${ll.lng.toFixed(5)}`;
    }
    if (endMarker) {
        const ll = endMarker.getLatLng();
        document.getElementById('input-end').value = `${ll.lat.toFixed(5)}, ${ll.lng.toFixed(5)}`;
    }
    document.getElementById('btn-route').disabled = !(startMarker && endMarker);
}

// Sekunden -> "H:MM h", "M:SS min" bzw. "S s"
function formatDuration(seconds) {
    const s = Math.round(seconds);
    if (s < 60) return `${s} s`;
    if (s < 3600) return `${Math.floor(s / 60)}:${String(s % 60).padStart(2, '0')} min`;
    const h = Math.floor(s / 3600), m = Math.floor((s % 3600) / 60);
    return `${h}:${String(m).padStart(2, '0')} h`;
}

function formatKm(km) {
    return km < 1 ? `${Math.round(km * 1000)} m` : `${km.toFixed(2)} km`;
}

function showRouteInfo(timeSeconds, distanceKm) {
    const info = document.getElementById('route-info');
    info.classList.remove('hidden');
    document.getElementById('time-value').textContent = formatDuration(timeSeconds);
    document.getElementById('km-value').textContent = distanceKm != null ? formatKm(distanceKm) : '—';
    document.getElementById('km-row').hidden = distanceKm == null;
}

function hideRouteInfo() {
    document.getElementById('route-info').classList.add('hidden');
}

// Lotfußpunkte von Start/Ziel mit Linie zum Marker
function showSnapPoints(data) {
    if (snapLayer) { map.removeLayer(snapLayer); snapLayer = null; }
    const group = L.layerGroup();
    const add = (snap, marker) => {
        if (!snap || !marker) return;
        const p = L.latLng(snap.point[0], snap.point[1]);
        L.polyline([marker.getLatLng(), p], { color: '#64748b', weight: 2, dashArray: '4 4' }).addTo(group);
        L.circleMarker(p, { radius: 4, color: '#334155', weight: 2, fillColor: '#ffffff', fillOpacity: 1 })
            .bindTooltip(`auf Straße: ${Math.round(snap.dist_m)} m`).addTo(group);
    };
    add(data.snap_start, startMarker);
    add(data.snap_target, endMarker);
    group.addTo(map);
    snapLayer = group;
}

function clearRoute() {
    if (routeLayer) { map.removeLayer(routeLayer); routeLayer = null; }
    if (snapLayer) { map.removeLayer(snapLayer); snapLayer = null; }
    hideRouteInfo();
}

// Ereignisse
map.on('click', function (e) {
    if (placingMode === 'start') { setStartMarker(e.latlng); setPlacingMode(null); }
    else if (placingMode === 'end') { setEndMarker(e.latlng); setPlacingMode(null); }
});

document.getElementById('btn-place-start').addEventListener('click', () => {
    setPlacingMode(placingMode === 'start' ? null : 'start');
});
document.getElementById('btn-place-end').addEventListener('click', () => {
    setPlacingMode(placingMode === 'end' ? null : 'end');
});
document.addEventListener('keydown', e => { if (e.key === 'Escape') setPlacingMode(null); });

document.getElementById('btn-clear').addEventListener('click', function () {
    if (startMarker) { map.removeLayer(startMarker); startMarker = null; }
    if (endMarker)   { map.removeLayer(endMarker);   endMarker   = null; }
    document.getElementById('input-start').value = '';
    document.getElementById('input-end').value   = '';
    setPlacingMode(null);
    clearRoute();
    if (typeof clearSequenced === 'function') clearSequenced();
    document.getElementById('btn-route').disabled = true;
});

// Datensatz-Info, Karte auf Datensatz ausrichten
apiInfo().then(info => {
    const el = document.getElementById('dataset-info');
    const fmt = n => (n || 0).toLocaleString('de-DE');
    const src = (info.dataset || '').split(/[\\/]/).pop();
    el.textContent = `Datensatz ${src}: ` +
        `${fmt(info.nodes)} Knoten, ${fmt(info.edges)} Kanten, ${fmt(info.pois)} POIs`;
    // CH-Verfahren nur mit geladener CH
    if (!info.ch_time && !info.ch_distance)
        document.querySelectorAll('#seq-method option[value^="ch-"]').forEach(o => { o.disabled = true; });
    if (Array.isArray(info.bbox)) {
        const bounds = L.latLngBounds([info.bbox[0], info.bbox[1]], [info.bbox[2], info.bbox[3]]);
        if (!bounds.contains(map.getCenter())) map.fitBounds(bounds);
    }
}).catch(() => {
    document.getElementById('dataset-info').textContent = 'Server nicht erreichbar.';
});
