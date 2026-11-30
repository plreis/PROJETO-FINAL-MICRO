"""Teste de bancada pelo PC. A placa usa o console do MicroPython oficial."""

import argparse
import subprocess
import sys
import time


def comando(porta, operacao):
    instrucao = (
        "from machine import Pin\n"
        "from onewire import OneWire\n"
        "fio = OneWire(Pin(27))\n"
        "if not fio.reset(): raise OSError('sem pulso de presenca no GPIO27')\n"
        + operacao
    )
    processo = subprocess.run(
        [sys.executable, "-m", "mpremote", "connect", porta, "resume",
         "exec", instrucao],
        capture_output=True, text=True, timeout=12, check=True,
    )
    return processo.stdout.strip()


def medir(porta):
    comando(porta, "fio.writebyte(0xEE)")
    time.sleep(1.1)  # O PC aguarda a conversão. A placa permanece livre.
    bruto = int(comando(porta, "fio.writebyte(0xAA)\nprint(fio.readbyte())"))
    temperatura = bruto - 256 if bruto >= 128 else bruto
    if not -55 <= temperatura <= 125:
        raise ValueError(f"leitura fora da faixa do DS1821: {temperatura} °C")
    return temperatura


if __name__ == "__main__":
    argumentos = argparse.ArgumentParser(description=__doc__)
    argumentos.add_argument("porta", help="porta serial do ESP32 com MicroPython")
    porta = argumentos.parse_args().porta
    try:
        for indice in range(1, 6):
            print(f"Leitura {indice}: {medir(porta)} °C", flush=True)
    except subprocess.CalledProcessError as erro:
        sys.exit(erro.stderr.strip() or erro.stdout.strip() or str(erro))
    except (OSError, ValueError, subprocess.TimeoutExpired) as erro:
        sys.exit(str(erro))
