// POIs eines Tag-Filters im Kreis um einen Mittelpunkt anzeigen

let poiLayer = null;

// Kreis -> umschließendes Rechteck in Grad
function radiusToBbox(center, radiusM) {
    const R = 6371000;
    const dlat = (radiusM / R) * (180 / Math.PI);
    const dlng = dlat / Math.cos(center.lat * Math.PI / 180);
    return { latMin: center.lat - dlat, lngMin: center.lng - dlng, latMax: center.lat + dlat, lngMax: center.lng + dlng };
}

async function loadPOIs() {
    const filter = document.getElementById('poi-filter').value.trim();
    const radius = parseFloat(document.getElementById('poi-radius').value) || 2000;
    const centerSel = document.getElementById('poi-center').value;
    const status = document.getElementById('poi-status');
    if (!filter) { status.textContent = 'Bitte einen Filter angeben, z. B. amenity=fuel.'; return; }

    // Zentrum: Start, Ziel oder Kartenmitte
    let center;
    if (centerSel === 'start') center = getStartCoords();
    else if (centerSel === 'end') center = getEndCoords();
    else center = map.getCenter();
    if (!center) { status.textContent = 'Kein Zentrum verfügbar.'; return; }

    status.textContent = 'Lade POIs…';
    try {
        const data = await apiPois(filter, radiusToBbox(center, radius));
        if (poiLayer) { map.removeLayer(poiLayer); poiLayer = null; }
        // Server filtert nach Rechteck, hier zusätzlich auf Kreis
        const inCircle = f => center.distanceTo(L.latLng(f.geometry.coordinates[1], f.geometry.coordinates[0])) <= radius;
        poiLayer = L.geoJSON(data, {
            filter: inCircle,
            pointToLayer: (feature, latlng) => L.circleMarker(latlng, {
                radius: 8, fillColor: '#facc15', color: 'white', weight: 2, fillOpacity: 0.9,
            }),
            onEachFeature: (feature, layer) => {
                const tags = feature.properties.tags || {};
                const label = tags.name || tags.amenity || tags.shop || Object.values(tags)[0] || 'POI';
                const rows = Object.entries(tags)
                    .map(([k, v]) => `<span style="color:#6b7280">${escapeHtml(k)}</span> = ${escapeHtml(v)}`).join('<br>');
                layer.bindPopup(`<b>${escapeHtml(label)}</b><br>${rows}`);
            },
        }).addTo(map);
        const shown = poiLayer.getLayers().length;
        let txt = `${shown} POI${shown !== 1 ? 's' : ''} im Umkreis`;
        if (data.truncated) txt += ' (Ausschnitt gekürzt)';
        if (data.unknown && data.unknown.length) txt += ` · unbekannt im Datensatz: ${data.unknown.join(', ')}`;
        status.textContent = txt;
    } catch (err) {
        console.error(err);
        status.textContent = 'Fehler: ' + err.message;
    }
}

function clearPOIs() {
    if (poiLayer) { map.removeLayer(poiLayer); poiLayer = null; }
    document.getElementById('poi-status').textContent = '';
}

document.getElementById('btn-load-pois').addEventListener('click', loadPOIs);
document.getElementById('btn-clear-pois').addEventListener('click', clearPOIs);
