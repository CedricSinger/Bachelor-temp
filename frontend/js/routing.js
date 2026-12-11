// Einfache Route Start -> Ziel

const ROUTE_STYLE = { color: '#2563eb', weight: 5, opacity: 0.8, smoothFactor: 1 };

// Adresssuche über Nominatim
async function geocodeAddress(query) {
    const url = `https://nominatim.openstreetmap.org/search?q=${encodeURIComponent(query)}&format=json&limit=1&accept-language=de`;
    const res = await fetch(url);
    const data = await res.json();
    if (!data.length) return null;
    return L.latLng(parseFloat(data[0].lat), parseFloat(data[0].lon));
}

function parseCoords(str) {
    const parts = str.split(',').map(s => parseFloat(s.trim()));
    if (parts.length === 2 && !isNaN(parts[0]) && !isNaN(parts[1])) return L.latLng(parts[0], parts[1]);
    return null;
}

// Eingabe als Koordinaten, sonst als Adresse
async function resolveInput(inputId, setMarkerFn) {
    const val = document.getElementById(inputId).value.trim();
    if (!val) return;
    const coords = parseCoords(val);
    if (coords) { setMarkerFn(coords); map.setView(coords, map.getZoom()); return; }
    try {
        const latlng = await geocodeAddress(val);
        if (latlng) { setMarkerFn(latlng); map.setView(latlng, 15); }
        else alert(`Adresse nicht gefunden: "${val}"`);
    } catch {
        alert('Adresssuche fehlgeschlagen. Ist eine Internetverbindung vorhanden?');
    }
}

async function calculateRoute() {
    const start = getStartCoords();
    const end = getEndCoords();
    if (!start || !end) return;
    const btn = document.getElementById('btn-route');
    btn.disabled = true;
    btn.textContent = 'Berechne…';
    try {
        const data = await apiRoute({ start: [start.lat, start.lng], target: [end.lat, end.lng], stops: [],
                                      metric: selectedMetric() });
        clearRoute();
        if (!data.ok || !data.found) {
            alert(routeMessages(data) || 'Keine Route gefunden.');
            return;
        }
        routeLayer = L.geoJSON(data.legs, { style: ROUTE_STYLE }).addTo(map);
        showSnapPoints(data);
        map.fitBounds(routeLayer.getBounds(), { padding: [60, 60] });
        showRouteInfo(data.time_s, data.length_km);
    } catch (err) {
        console.error(err);
        alert('Fehler bei der Routenberechnung: ' + err.message);
    } finally {
        btn.disabled = !(startMarker && endMarker);
        btn.textContent = 'Route berechnen';
    }
}

document.getElementById('input-start').addEventListener('keydown', e => {
    if (e.key === 'Enter') resolveInput('input-start', setStartMarker);
});
document.getElementById('input-end').addEventListener('keydown', e => {
    if (e.key === 'Enter') resolveInput('input-end', setEndMarker);
});
document.getElementById('btn-route').addEventListener('click', calculateRoute);

function selectedMetric() {
    return document.getElementById('route-metric').value;
}

// Bei Metrikwechsel Einheit der ersten Schranke anpassen
document.getElementById('route-metric').addEventListener('change', () => {
    const isTime = selectedMetric() === 'time';
    document.getElementById('seq-dstart-unit').textContent = isTime ? 's' : 'km';
    document.getElementById('seq-dstart').value = isTime ? 600 : 10;
});
