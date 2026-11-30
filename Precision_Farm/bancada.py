import csv
import io
import json
import re
import sqlite3
from contextlib import closing
from datetime import datetime, timezone
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from statistics import mean, stdev
from urllib.parse import parse_qs

DB = Path(__file__).with_name("bancada.sqlite3")
STEPS = ("ar", "terra_seca", "terra_regada_1min", "terra_regada_10min", "agua")
FIELDS = ("temperatura_inicio", "ur_inicio", "temperatura_fim", "ur_fim", "agua_ml")

with closing(sqlite3.connect(DB)) as db, db:
    db.execute("CREATE TABLE IF NOT EXISTS coleta (sessao TEXT, etapa TEXT, adc TEXT, hora TEXT, PRIMARY KEY(sessao, etapa))")
    db.execute("CREATE TABLE IF NOT EXISTS ambiente (sessao TEXT PRIMARY KEY, dados TEXT)")


class Handler(BaseHTTPRequestHandler):
    def respond(self, status, content="", mime="text/plain"):
        body = content.encode("utf-8") if isinstance(content, str) else content
        self.send_response(status)
        self.send_header("Content-Type", f"{mime}; charset=utf-8")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(body)

    def do_POST(self):
        try:
            size = int(self.headers.get("Content-Length", "0"))
            if not 0 < size <= 4096:
                raise ValueError()
            body = self.rfile.read(size)
            with closing(sqlite3.connect(DB)) as db, db:
                if self.path == "/coleta":
                    data = json.loads(body)
                    sessao, etapa, adc = data["sessao"], data["etapa"], data["adc"]
                    if (not re.fullmatch(r"[a-f0-9]{8}", sessao) or etapa not in STEPS
                            or len(adc) != 30 or any(type(v) is not int or not 0 <= v <= 4095 for v in adc)):
                        raise ValueError()
                    db.execute("INSERT OR IGNORE INTO coleta VALUES (?, ?, ?, ?)",
                               (sessao, etapa, json.dumps(adc), datetime.now(timezone.utc).isoformat()))
                elif self.path == "/ambiente":
                    form = parse_qs(body.decode())
                    sessao = form["sessao"][0].strip()
                    if not re.fullmatch(r"[a-f0-9]{8}", sessao):
                        raise ValueError()
                    old = db.execute("SELECT dados FROM ambiente WHERE sessao=?", (sessao,)).fetchone()
                    values = json.loads(old[0]) if old else {}
                    for key in FIELDS:
                        if key in form:
                            value = float(form[key][0].replace(",", "."))
                            low, high = (0, 100) if key.startswith("ur") else (
                                (0, 100000) if key == "agua_ml" else (-50, 80))
                            if not low <= value <= high:
                                raise ValueError()
                            values[key] = value
                    db.execute("INSERT OR REPLACE INTO ambiente VALUES (?, ?)", (sessao, json.dumps(values)))
                else:
                    self.respond(404)
                    return
        except (ValueError, KeyError, TypeError, AttributeError):
            self.respond(400, "Dados invalidos.")
            return
        self.respond(200, "Salvo. Volte à página inicial para ver as coletas.")

    def do_GET(self):
        with closing(sqlite3.connect(DB)) as db:
            rows = db.execute("SELECT sessao, etapa, adc, hora FROM coleta ORDER BY hora").fetchall()
            ambient = {key: json.loads(value) for key, value in db.execute("SELECT * FROM ambiente")}
        if self.path == "/coletas.csv":
            out = io.StringIO()
            writer = csv.writer(out)
            writer.writerow(("sessao", "etapa", "recebido_utc", "amostra", "adc", *FIELDS))
            for sessao, etapa, raw, hora in rows:
                for index, adc in enumerate(json.loads(raw), 1):
                    writer.writerow((sessao, etapa, hora, index, adc,
                                     *(ambient.get(sessao, {}).get(key, "") for key in FIELDS)))
            self.respond(200, out.getvalue(), "text/csv")
        elif self.path == "/":
            page = ['<!doctype html><html lang="pt-BR"><meta charset="utf-8"><title>Bancada ESP32</title>',
                    '<h1>Bancada ESP32</h1><form method="post" action="/ambiente">',
                    '<label>Sessão do monitor serial <input name="sessao" required pattern="[a-f0-9]{8}"></label>']
            for key, label in zip(FIELDS, ("Temperatura inicial (°C)", "UR inicial (%)",
                                           "Temperatura final (°C)", "UR final (%)", "Volume da rega (mL)")):
                page.append(f'<p><label>{label} <input type="number" step="any" name="{key}"></label></p>')
            page.append('<button>Salvar ambiente</button></form><p><a href="/coletas.csv">Exportar CSV</a></p>')
            page.append('<table border="1"><tr><th>Sessão<th>Etapa<th>Mín.<th>Média<th>Máx.<th>Desvio padrão')
            summaries = {}
            for sessao, etapa, raw, _ in rows:
                adc = json.loads(raw)
                page.append(f"<tr><td>{sessao}<td>{etapa}<td>{min(adc)}<td>{mean(adc):.1f}"
                            f"<td>{max(adc)}<td>{stdev(adc):.1f}")
                summaries.setdefault(sessao, {})[etapa] = adc
            page.append("</table>")
            for sessao, stages in summaries.items():
                dry = stages.get("terra_seca")
                wet = stages.get("terra_regada_10min")
                if dry and wet:
                    delta = mean(wet) - mean(dry)
                    separated = max(dry) < min(wet) or max(wet) < min(dry)
                    if separated:
                        page.append(f"<p>{sessao} — Referências da escala do substrato: "
                                    f"0% = {mean(dry):.1f} ADC, 100% = {mean(wet):.1f} ADC. "
                                    f"Variação após rega: {delta:+.1f} ADC.</p>")
                    else:
                        page.append(f"<p>{sessao} — Faixas seca e regada se sobrepõem. Repita antes de calibrar.</p>")
            for sessao, values in ambient.items():
                page.append(f"<p>{sessao} — Ambiente: " +
                            ", ".join(f"{key} = {values[key]:g}" for key in FIELDS if key in values) + "</p>")
            self.respond(200, "".join(page), "text/html")
        else:
            self.respond(404)


if __name__ == "__main__":
    server = ThreadingHTTPServer(("0.0.0.0", 8765), Handler)
    print("Servidor da bancada ouvindo em 0.0.0.0:8765...")
    server.serve_forever()
