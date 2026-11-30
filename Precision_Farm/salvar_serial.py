#!/usr/bin/env python3
"""
Capturador automático de dados USB da bancada do ESP32.
Lê a porta /dev/ttyACM0, exibe as mensagens do roteiro na tela e salva o CSV automaticamente.
"""

import sys
import serial
import time
from pathlib import Path

PORTA = sys.argv[1] if len(sys.argv) > 1 else "/dev/ttyACM0"
BAUD = 115200
ARQUIVO_CSV = Path(__file__).with_name("coletas_calibracao.csv")
ARQUIVO_LOG = Path(__file__).with_name("sessao_calibracao.log")

print(f"============================================================")
print(f" Conectando na porta {PORTA} ({BAUD} baud)...")
print(f" O CSV sera salvo automaticamente em: {ARQUIVO_CSV.name}")
print(f" Pressione Ctrl+C para encerrar quando terminar.")
print(f"============================================================\n")

try:
    ser = serial.Serial(PORTA, BAUD, timeout=1)
except Exception as e:
    print(f"Erro ao abrir a porta {PORTA}: {e}")
    sys.exit(1)

coletando_csv = False
csv_linhas = []

with open(ARQUIVO_LOG, "a", encoding="utf-8") as f_log:
    f_log.write(f"\n--- Sessao iniciada em {time.strftime('%Y-%m-%d %H:%M:%S')} ---\n")
    try:
        while True:
            linha = ser.readline().decode("utf-8", errors="replace")
            if not linha:
                continue

            # Exibe no terminal e salva no log
            sys.stdout.write(linha)
            sys.stdout.flush()
            f_log.write(linha)
            f_log.flush()

            texto = linha.strip()

            if "etapa,amostra,adc_bruto,tensao_v" in texto:
                coletando_csv = True
                csv_linhas = [texto + "\n"]
                continue

            if coletando_csv:
                if texto.startswith("====") or not texto:
                    coletando_csv = False
                    with open(ARQUIVO_CSV, "w", encoding="utf-8") as f_csv:
                        f_csv.writelines(csv_linhas)
                    print(f"\n>>> [SUCESSO] {len(csv_linhas)-1} registros salvos em {ARQUIVO_CSV.resolve()} <<<\n")
                elif "," in texto:
                    csv_linhas.append(texto + "\n")

    except KeyboardInterrupt:
        print("\n\nMonitor serial encerrado pelo usuario.")
    finally:
        ser.close()
