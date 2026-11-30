# Ensaio da sonda DS1821 no GPIO27

O programa ler_sonda.py roda no computador. Ele usa o console serial do MicroPython oficial para executar transações 1-Wire avulsas. O ensaio funciona com uma sonda em modo 1-Wire. A opção de inicialização em modo termostato pode ter sido gravada anteriormente na EEPROM da peça. Nesse caso, verificar a seção “Returning to 1-Wire Mode” da ficha antes de diagnosticar defeito.

1. Identifique VDD, GND e DQ pelo fornecedor. Ligue VDD em 3V3, GND em GND, DQ em GPIO27 e 4,7 kΩ entre DQ e 3V3. Desligue as fontes da bomba e das cargas. Feche o monitor serial da IDE.
2. Use preferencialmente um ESP32 clássico de bancada, com 4 MiB de flash ou mais. A gravação do MicroPython substitui o aplicativo atual. O binário oficial ESP32_GENERIC v1.29.0 incluído é gravado a partir de **0x1000**. Uma instalação limpa apaga os dados anteriores; preserve-os antes caso precise deles. Siga o procedimento de instalação para a placa na página oficial.
3. No computador, dentro desta pasta e com um ambiente virtual Python ativo, instale as ferramentas e use a porta real da placa:

```bash
python -m pip install mpremote esptool
python -m esptool --chip esp32 --port PORTA write-flash 0x1000 ESP32_GENERIC-20260824-v1.29.0.bin
python ler_sonda.py PORTA
```

O teste solicita cinco leituras inteiras. Observe a primeira à temperatura ambiente e aqueça a ponta suavemente com a mão. Repita com DQ desconectado: o programa deve acusar falta de presença. O DS1821 comunica-se sem endereço ROM e exige uso exclusivo desse barramento. O teste usa somente leitura do registrador de temperatura e início de conversão; preserva a configuração não volátil. Uma leitura isolada ou constante não comprova a exatidão térmica.

Firmware baixado do distribuidor, SHA-256 e67ad6015a0a504c1fec9aa9bbf589d0432ed28e62546f4f8dd8a147f8bd95f6. O programa do PC é um instrumento de ensaio separado do aplicativo ESP-IDF da estufa.

[MicroPython para ESP32](https://micropython.org/download/ESP32_GENERIC/) · [Ficha do DS1821, transações nas páginas 9–11](https://www.analog.com/media/en/technical-documentation/data-sheets/DS1821.pdf)
