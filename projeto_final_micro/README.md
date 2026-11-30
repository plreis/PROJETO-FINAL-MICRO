# Caixa controladora de cultivo: montagem e firmware

[Diagrama do Wokwi](diagram.json) · [Firmware](../Precision_Farm/main/) · [Croqui do tablet](Projeto%20microcontrolados_261128_154842.pdf) · [Tickets](../.scratch/controlador-cultivo/issues/)

O sistema atende à estufa ou ao cultivo de precisão descrito no croqui. O ESP32 decide sozinho, sem computador:

| Função | Entrada | Saída | Regra |
|---|---|---|---|
| **Rega** | Sonda capacitiva de solo | Módulo PWM → bomba | Abaixo do **limiar de rega**, aplica pulsos com a potência escolhida. Pausa para a água infiltrar e para no **alvo** |
| **Exaustão** | DS1821 (ar ambiente) | Relé **R1** | Liga em T ≥ limite e desliga em T ≤ limite inferior (histerese) |
| **Iluminação** | Relógio interno | Relé **R2** | **Fotoperíodo** de 24 h: acesa nas primeiras N horas (18 h vega, 12 h flora) |
| **IHM** | 3 botões (8 combinações) | LCD 16×2 | Telas em tempo real e menu de configuração gravado na flash |

## Blocos

```mermaid
flowchart LR
    solo[Sonda de solo] -->|ADC GPIO34| cpu
    temp[DS1821 ar] <-->|1-Wire RMT GPIO27| cpu
    bot[3 botões] -->|GPIO 13/14/33| cpu
    cpu[ESP32 + FreeRTOS] -->|4 bits| lcd[LCD 16x2]
    cpu -->|PWM GPIO25| pwm[Módulo PWM] --> bomba[Bomba]
    cpu -->|GPIO26| r1[Relé R1] --> ex[Bornes exaustor]
    cpu -->|GPIO23| r2[Relé R2] --> luz[Bornes painel LED]
```

Software. **Um** temporizador de hardware acorda todas as tarefas, e elas conversam **só por filas**. O código não usa `delay`, `millis` nem espera ocupada:

```mermaid
flowchart LR
    T((GPTimer 200 µs)) -.notifica.-> S & TE & B & C & I & TL
    T -.passo a passo.-> LCD[driver LCD]
    S[tarefa_solo 10 ms] -->|fila_solo| C
    TE[tarefa_temperatura 250 ms] -->|fila_temperatura| C
    B[tarefa_botoes 10 ms] -->|fila_botoes| I
    I[tarefa_ihm 50 ms] -->|fila_configuracao| C & S
    I -->|fila_comandos| C
    C[tarefa_controle 100 ms] -->|fila_estado| I & TL[tarefa_telemetria 1 s]
    I -->|fila do LCD| LCD
```

## Pinagem final (ESP32 DevKit V1, 30 pinos)

| Peça | Pino da peça | ESP32 (serigrafia) | Observação |
|---|---|---|---|
| Sonda capacitiva de solo | VCC / GND / AOUT | 3V3 / GND / **D34** | **Mesmo pino da calibração:** 3188 (seco) e 1282 (água) continuam válidos |
| DS1821 | VDD / GND / DQ | 3V3 / GND / **D27** | **4,7 kΩ entre DQ e 3V3** (obrigatório) |
| LCD 16×2 | VSS, RW, BLK | GND | RW no GND: só escrita |
| | VDD | VIN (5 V) | |
| | VO | cursor do trimpot 10 kΩ | extremos do trimpot em 5 V e GND (contraste) |
| | RS / E | **D21** / **D22** | |
| | D4 / D5 / D6 / D7 | **D18** / **D19** / **RX2** (16) / **TX2** (17) | D0–D3 livres |
| | BLA | 5 V (via resistor) | veja abaixo |
| Botão MENU (esquerda) | um terminal / outro | **D13** / GND | pull-up interno, sem resistor externo |
| Botão − (meio) | | **D14** / GND | |
| Botão + (direita) | | **D33** / GND | |
| Módulo 2 relés SRD-05VDC | VCC / GND | VIN (5 V) / GND | jumper JD-VCC↔VCC colocado |
| | IN1 → **R1 exaustor** | **D26** | ativo em nível **baixo** |
| | IN2 → **R2 luz** | **D23** | ativo em nível **baixo** |
| Módulo PWM da bomba | SIG / GND | **D25** / GND | V+/V− da fonte da bomba no módulo |

O **potenciômetro de 10 kΩ** que regulava a bomba agora serve de **contraste do LCD**. No croqui, a potência e a vazão da bomba são ajustadas no menu, e o GPIO32 fica livre.

### Pontos de atenção na montagem

- **Backlight (BLA/BLK).** Muitos LCDs 16×2 já trazem o resistor do backlight na placa. Confira com o multímetro e, se não houver, ligue BLA ao 5 V por 100–220 Ω.
- **LCD a 5 V com ESP32 a 3,3 V.** Funciona porque o RW fica no GND: o LCD só recebe sinais e nunca envia 5 V ao ESP32. Se aparecerem caracteres estranhos, ajuste o contraste antes de suspeitar da fiação.
- **Relés.** O firmware deixa IN1/IN2 em nível alto (3,3 V) para desligar e em nível baixo para ligar. Ele programa o nível de repouso antes de configurar o pino, então o relé não dá pulso no boot. Se algum relé não soltar com 3,3 V, retire o jumper e ligue **VCC = 3V3** e **JD-VCC = 5 V**, com o GND comum.
- **Cargas externas.** Cada borne R1/R2 é só uma chave (COM ↔ NA). Monte o circuito como **+ da fonte da carga → COM → NA → + da carga** e ligue o − da carga direto na própria fonte. Deixe o NF livre.
- **DS1821.** O firmware reconhece o sensor pelo bit 6 do registrador de status, que vale sempre 1. Ele só lê e nunca grava a EEPROM do sensor. Se a tela de diagnóstico mostrar `AUSENTE` com a fiação correta, o sensor pode ter vindo configurado em modo termostato (T/R = 1). Nesse caso, avise que acrescentamos a rotina de retorno ao modo 1-Wire da folha de dados.
- **Alimentação.** O USB alimenta o ESP32, o LCD e as bobinas dos relés, menos de 300 mA no total. Bomba, exaustor e painel LED usam fontes próprias.

## Painel: as 8 combinações dos 3 botões

Os botões formam um código de 3 bits. O evento é enviado quando os botões são **soltos**, para que apertar dois juntos não dispare a função de um só.

| Código | Botões | Na tela principal | No menu |
|---|---|---|---|
| 000 | nenhum | repouso | repouso |
| 001 | MENU | entra no menu | próximo item (depois do último, salva e sai) |
| 010 | − | tela anterior | diminui o valor (segurar = repete) |
| 100 | + | próxima tela | aumenta o valor (segurar = repete) |
| 011 | MENU e − | — | item anterior |
| 101 | MENU e + | — | **salva na flash** e sai |
| 110 | − e + | **rega manual** (1 pulso, também libera o bloqueio) | idem |
| 111 | os três por 3 s | **restaura valores de fábrica** | idem |

O menu salva sozinho depois de 30 s sem tecla. Na tela principal, depois de 20 s sem tecla, as telas passam sozinhas a cada 4 s.

**Telas principais:** resumo (solo, temperatura, R/E/L), rega (estado e tempo restante), luz (fase e tempo até a troca), exaustor, água aplicada (estimativa) e diagnóstico (ADC do solo e modelo do sensor).

**Itens do menu (16):**

| # | Item | Padrão | Faixa |
|---|---|---|---|
| 1 | Rega liga abaixo | 40 % | 5–90 % |
| 2 | Rega para acima | 55 % | 10–100 % |
| 3 | Potência bomba (duty do PWM) | 80 % | 10–100 %, passo 5 |
| 4 | Pulso de rega | 10 s | 1–120 s |
| 5 | Pausa para infiltrar | 60 s | 5–900 s |
| 6 | Vazão da bomba a 100 % | 20 mL/min | 1–2000 (só para estimar o volume) |
| 7 | Exaustor liga ≥ | 30 °C | 15–50 °C |
| 8 | Exaustor desliga ≤ | 28 °C | 10–49 °C |
| 9 | Luz horas/dia | 18 h (VEGA) | 0–24 h (12 h = FLORA) |
| 10–12 | Modo bomba / exaustor / luz | AUTO | AUTO, DESLIGADO, LIGADO (a bomba não tem LIGADO) |
| 13 | Calib. solo seco | 3188 | **+** grava a leitura atual · **−** volta ao padrão |
| 14 | Calib. molhado | 1282 | idem |
| 15 | Demonstração | NÃO | SIM: 1 h do ciclo de luz passa em 10 s |
| 16 | Reiniciar ciclo | — | **+** acende a luz agora e recomeça as 24 h |

## Lógica de controle

- **Rega por pulsos.** O ciclo é AGUARDA → REGANDO (pulso) → PAUSA (infiltração) → mede de novo. A rega para quando atinge o alvo. Se 4 pulsos seguidos não subirem a umidade em pelo menos 2 %, a rega fica **BLOQUEADA**, porque o reservatório pode estar vazio ou a sonda fora da terra. Para liberar, use − e + juntos. Com a sonda fora da faixa elétrica (ADC < 200 ou > 3900), a rega automática não liga.
- **Exaustão.** Se o sensor sumir, o exaustor **liga por segurança** e o LCD avisa. A exceção são os primeiros 5 s após ligar a caixa, enquanto o DS1821 faz a primeira medição, para o R1 não fechar a cada partida.
- **Luz.** Não há relógio de tempo real: o ciclo de 24 h conta a partir do último "Reiniciar ciclo". A posição é gravada na flash a cada 10 min e retomada depois de uma queda de energia.

## Compilar, gravar e coletar dados

**No VS Code (extensão ESP-IDF).** Abra `controlador_cultivo.code-workspace` (**File → Open Workspace from File**). Ele abre o firmware e esta pasta na mesma janela. A pasta `Precision_Farm/.vscode` já aponta para o ESP-IDF 6.1, a porta `/dev/ttyACM0` e a gravação por UART.

1. Na barra de baixo, confira que a pasta ativa é **Firmware (ESP-IDF)**, o alvo é `esp32` e a porta é a da placa. Clique na porta para trocá-la.
2. Use os ícones da barra: **Build**, **Flash**, **Monitor**, ou o da chama (**Build, Flash and Monitor**). Também estão em `Ctrl+Shift+P` → "ESP-IDF: …".
3. Para sair do monitor, use `Ctrl+]`. Só um programa pode usar a porta serial por vez.

A extensão só chama o `idf.py` e usa a mesma pasta `build`, então dá para alternar com o terminal:

```bash
source ~/.espressif/tools/activate_idf_v6.1.sh
cd Precision_Farm
idf.py build
idf.py -p /dev/ttyACM0 flash monitor
```

A serial (115200 baud) imprime uma linha por segundo, pronta para os gráficos do relatório:

```
DADOS,tempo_s,umidade_pct,adc_solo,temperatura_c,bomba_pct,exaustor,luz,rega,agua_ml
DADOS,12,41.3,2402,26.0,0,0,1,aguarda,0.0
```

Para guardar um ensaio, use `idf.py -p /dev/ttyACM0 monitor | tee ensaio.log` e depois `grep ^DADOS ensaio.log > ensaio.csv`.

## Simulação no Wokwi

- **VS Code.** Instale a extensão **Wokwi Simulator** (`wokwi.wokwi-vscode`) e ative a licença gratuita com **Wokwi: Request a New License**. Com o workspace aberto, execute **Wokwi: Select Config File** → `projeto_final_micro/wokwi.toml` e depois **Wokwi: Start Simulator**. A simulação usa o último build, então compile antes.
- **wokwi.com.** Crie um projeto ESP32 e cole o `diagram.json`. Rode `idf.py merge-bin` e use **F1 → Upload Firmware and Start Simulation** com `Precision_Farm/build/merged-binary.bin`.
- Teclas **1, 2, 3** = MENU, −, +. Segure duas teclas juntas para as combinações. Gire o potenciômetro "solo" para simular a umidade e clique no sensor para mudar a temperatura.
- O Wokwi não tem DS1821, então o diagrama usa um DS18B20. O firmware detecta o modelo sozinho, e a tela de diagnóstico mostra qual encontrou.
- Os LEDs azul e branco representam o exaustor e o painel LED. Na caixa real, essas cargas têm fonte própria.

## Ordem de montagem e teste (um bloco por vez)

1. **ESP32 + LCD + trimpot.** Grave o firmware e gire o trimpot até ler "Cultivo ESP32".
2. **Botões.** MENU entra no menu e − / + mudam o valor. Confira as três teclas.
3. **Sonda de solo.** Na tela de diagnóstico, no ar deve ler perto de 3188 e na água perto de 1282.
4. **DS1821.** A tela de diagnóstico deve mostrar `Sensor DS1821`. Segure a ponta com a mão e veja a temperatura subir no resumo.
5. **Relés sem carga.** Use o modo exaustor/luz LIGADO e DESLIGADO. Ouça o clique e meça a continuidade COM–NA. Aperte EN (reset) e confira que nenhum relé fecha durante o boot.
6. **Bomba.** Com o módulo PWM ligado, use − e + juntos para a rega manual e confira o pulso na bomba.
7. **Cargas externas** nos bornes. Só depois disso, feche a caixa.

**Roteiro rápido para a apresentação.** Ligue a Demonstração (18 h de luz passam em 3 min). Ponha o exaustor em 27/26 °C e aqueça o sensor com a mão. Tire a sonda da terra para a rega disparar.

## O que mudou e o que falta

- O firmware anterior (potenciômetro → bomba) está guardado em `Precision_Farm/versao_anterior/`. As pastas `bancada_solo`, `teste_sonda_gpio27` (exemplo para DS18B20) e `ensaio_ds1821` foram substituídas pelo firmware novo.
- **A calibração do solo não muda.** O pino, o canal, a atenuação e a resolução são os mesmos. A média continua sendo de 16 amostras, agora espaçadas de 10 ms.
- **Pendente para o relatório:** `esquema.pdf`/`esquema.svg` ainda mostram o potenciômetro no GPIO32 e precisam ser refeitos com esta pinagem. O VPD exige a umidade do ar, que este hardware não mede, então entra no relatório só como conceito.
