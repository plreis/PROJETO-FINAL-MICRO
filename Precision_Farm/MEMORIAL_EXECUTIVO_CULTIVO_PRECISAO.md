# MEMORIAL EXECUTIVO DE PROPOSTA DE PROJETO
## Oficina de Integração 2 — Engenharia de Computação (UTFPR-AP)

* **Título do Projeto:** Sistema Ciberfísico para Cultivo de Precisão (SCCP): Automação em Malha Fechada com ESP32, Protocolo Industrial e Supervisão Híbrida SCADA / IIoT
* **Autor:** Pedro Lucas dos Reis Silva (R.A.: 2272040)
* **Data:** Novembro de 2026

---

## 1. Sistema a ser Automatizado

O sistema proposto automatiza o **manejo hídrico e climático de uma unidade de cultivo protegido (estufa agrícola em substrato)**. Em modelos convencionais, a irrigação depende de temporizadores em malha aberta ou intervenção humana empírica, resultando em desperdício de água, lixiviação de nutrientes do solo e suscetibilidade a estresses hídricos.

O protótipo automatiza em **malha fechada**:
1. **Sensoriamento Dielétrico do Solo:** Medição contínua da umidade volumétrica por sonda capacitiva (imune à corrosão galvânica).
2. **Atuação Modulada de Irrigação:** Controle proporcional da minibomba d'água via PWM com acionamento por driver semicondutor (MOSFET), permitindo dosagem precisa da taxa de vazão.
3. **Parametrização Manual de Bancada:** Leitura de potenciômetro local (0–3,3V) para calibração hidrodinâmica e teste de vazão ($Q = V/\Delta t$) e altura manométrica ($H$).
4. **Proteção Eletrônica e Hidráulica:** Chaveamento de fonte industrial externa de 19V limitada rigidamente por software a 9V nominais, prevenindo queima do enrolamento da bomba.

---

## 2. Estrutura de Organização da Automação (Pirâmide ISA-95 / Escala Industrial)

Para que o projeto tenha aderência e viabilidade de aplicação em escala agroindustrial, sua arquitetura segue estritamente a hierarquia clássica de automação de sistemas:

| Nível ISA-95 | Camada | Ferramenta / Dispositivo | Função no Projeto |
| :--- | :--- | :--- | :--- |
| **Nível 0** | **Processo / Instrumentação** | Sensor Capacitivo v2.0 (GPIO34), Potenciômetro 10k (GPIO32), Driver MOSFET com diodo flyback, Minibomba CC. | Medição física de umidade/tensão e injeção do fluido no substrato. |
| **Nível 1** | **Controle de Campo (Borda)** | ESP32 DevKit V1 executando **FreeRTOS** (firmware em C/C++ com ESP-IDF). | Controle determinístico em tempo real, sobreamostragem do ADC, geração de PWM (LEDC), intertravamentos de segurança e servidor de protocolo de campo. |
| **Nível 2** | **Supervisão e Controle (SCADA)** | **SCADA-LTS** em execução em computador local (notebook/servidor de borda). | Sinótico gráfico de operação, ajuste de setpoints, monitoramento de alarmes de nível crítico e armazenamento de séries temporais em banco local. |
| **Nível 3** | **Integração e Comunicação Industrial** | **Modbus TCP (IEC 61158)** & **Servidor OPC UA (IEC 62541)**. | Padronização dos dados de processo para integração interoperável com PLCs, CLPs industriais e sistemas MES. |
| **Nível 4** | **IIoT & Telemetria em Nuvem** | **Supabase** (PostgreSQL em nuvem), Dashboard Web e Bot WhatsApp (**Baileys API**). | Sincronização remota de eventos, auditoria de dados 24h e envio proativo de alertas urgentes no celular do operador. |

---

## 3. Interfaces de Integração: Protocolos Industriais (Modbus TCP & OPC UA)

A sugestão pedagógica do uso de **OPC** e protocolos industriais é atendida por meio de uma **arquitetura híbrida de alto desempenho**:

1. **Protocolo de Campo (Borda $\leftrightarrow$ Gateway): Modbus TCP (porta 502)**
   * O ESP32 atua como Servidor Modbus TCP (`esp-modbus` no FreeRTOS).
   * **Vantagem:** Sobrecarga mínima de memória RAM ($< 15\text{ kB}$) e determinismo sobre rede local Ethernet/Wi-Fi.
   * **Mapa de Registradores:**
     * `Input Registers (30001–30004)`: Leituras analógicas (ADC Bruto Solo, Umidade %, Tensão Potenciômetro, Vazão estimada).
     * `Holding Registers (40001–40005)`: Setpoint de umidade mínima, Setpoint de umidade máxima, Limite PWM (teto de 9V), Tempo máx. de bomba ligada.
     * `Coils (00001–00002)`: Comando manual Liga/Desliga Bomba, Reset de Alarme.
     * `Discrete Inputs (10001–10002)`: Status da Bomba (Ligada/Desligada), Alarme de Solo Seco Crítico.

2. **Protocolo de Integração Industrial (Supervisório $\leftrightarrow$ Sistemas Corporativos): OPC UA**
   * O gateway local (SCADA-LTS ou servidor Node-RED/Python OPC UA) disponibiliza o espaço de endereçamento semântico (*AddressSpace*) padronizado pela norma **IEC 62541**:
     * `ns=2;s=Cultivo.Zona1.UmidadeSubstrato`
     * `ns=2;s=Cultivo.Zona1.BombaPWM_Atuacao`
     * `ns=2;s=Cultivo.Zona1.VazaoEstimada_Lh`
     * `ns=2;s=Cultivo.Zona1.Alarme_NivelCritico`
   * Permite que qualquer cliente industrial (Ignition, FactoryTalk, MatrikonOPC ou softwares de gestão agrícola) consuma e envie parâmetros com segurança criptográfica e autenticação por certificados.

---

## 4. Diagrama de Arquitetura do Sistema e Fluxo de Dados

```mermaid
flowchart TD
    subgraph Nivel0_1["Nível 0 e 1: Instrumentação & Borda"]
        S_Solo["Sensor Capacitivo<br/>GPIO34 (ADC1 CH6)"] --> ESP["ESP32 (FreeRTOS)<br/>Controle em Malha Fechada"]
        POT["Potenciômetro 10k<br/>GPIO32 (ADC1 CH4)"] --> ESP
        ESP -->|PWM 10-bit / LEDC| DRV["Driver MOSFET<br/>Chaveamento 19V -> 9V"]
        DRV --> BOMBA["Minibomba CC<br/>Circuito de Irrigação"]
    end

    subgraph Nivel2_3["Nível 2 e 3: Protocolo Industrial & Supervisório SCADA"]
        ESP <-->|Modbus TCP / Porta 502| SCADA["Supervisório SCADA-LTS<br/>(Notebook / Servidor Local)"]
        SCADA <-->|Servidor OPC UA<br/>IEC 62541| OPC_CLIENT["Clientes OPC Industriais<br/>(MES / PLCs / Matrikon)"]
    end

    subgraph Nivel4["Nível 4: IIoT, Nuvem & Notificações Proativas"]
        SCADA -->|HTTPS / REST| SUPABASE[("Nuvem Supabase<br/>PostgreSQL + Logs 24h")]
        SUPABASE --> WEB["Dashboard Web Remoto<br/>(Gestão & Gráficos)"]
        SCADA -->|Webhooks / Eventos| BOT["Bot WhatsApp (Baileys API)<br/>Alertas Proativos de Falha/Rega"]
    end
```

---

## 5. Diagrama Elétrico Esquemático da Borda

A alimentação da carga indutiva é isolada galvanicamente e referenciada pelo GND comum:

```text
               +19V DC (Fonte de Alimentação Externa)
                  |
                  +--------------------------------+
                  |                                |
                [ + ]                            [ K ]
              +-------+                          +---+ Diodo Flyback
              | BOMBA |                          |   | 1N4007 (Antiparalelo)
              +-------+                          +---+
                [ - ]                              |
                  |                                |
                  +---------------+----------------+
                                  |
                                  | DRAIN
                             +---------+
         ESP32 GPIO25        | MOSFET  | (ex: IRF520N / AOD4184)
       (Sinal PWM 3.3V) ---> | GATE    |
                |            +---------+
                |                 | SOURCE
              [10k]               |
            Pull-down             |
                |                 |
GND ESP32 ------+-----------------+----------------- GND Fonte 19V (COMUM)


SINAIS ANALÓGICOS (3.3V Máx):
  3.3V ESP32 -----[ POTENCIÔMETRO 10k ]----- GND
                          | (Cursor)
                          +-----> GPIO32 (ADC1 Canal 4)

  Sensor Capacitivo Solo:
    VCC  ---> 3.3V ESP32
    GND  ---> GND ESP32
    AOUT ---> GPIO34 (ADC1 Canal 6)
```

> [!IMPORTANT]
> **Cálculo da Restrição de Tensão PWM:**
> A fonte externa entrega $V_{in} = 19.0\,\text{V}$. Para limitar a saída eficaz em $V_{out} = 9.0\,\text{V}$, o Duty Cycle máximo ($D_{max}$) programado na task do FreeRTOS é calculado por:
> $$D_{max} = \frac{V_{out}}{V_{in}} = \frac{9.0}{19.0} \approx 47.37\%$$
> Em uma resolução PWM de 10 bits ($0 \text{ a } 1023$), o valor limite de contagem é rigorosamente travado em:
> $$\text{Duty}_{\text{limite}} = 1023 \times 0.4737 \approx 484$$

---

## 6. Procedimento Experimental de Bancada: Curva Hidrodinâmica e Dados Medidos

A caracterização mecânica do sistema de injeção hídrica foi validada experimentalmente em bancada física:

1. **Parâmetros de Operação:**
   * **Tensão aplicada:** $9,0\,\text{V}$ nominais (Duty Cycle de $47,37\%$ chaveando fonte de $19\,\text{V}$).
   * **Vazão Real Medida:** **$1,2\,\text{L/h}$** ($1200\,\text{mL}$ a cada $60\,\text{min}$).
2. **Equações Hidrodinâmicas do Protótipo:**
   * **Vazão volumétrica por minuto:**
     $$Q_{\text{min}} = \frac{1200\,\text{mL}}{60\,\text{min}} = 20,0\,\text{mL/min}$$
   * **Vazão volumétrica por segundo:**
     $$Q_{\text{s}} = \frac{20,0\,\text{mL}}{60\,\text{s}} \approx 0,333\,\text{mL/s} \quad (1\,\text{mL a cada } 3,0\text{ s})$$
3. **Aplicação no Algoritmo de Irrigação (Malha Fechada / SCADA):**
   Com essa taxa de vazão calibrada, o controlador converte diretamente a necessidade hídrica de dosagem em tempo de acionamento ($\Delta t$):
   $$\Delta t\,(\text{s}) = \frac{\text{Volume Desejado (mL)}}{0,333\,\text{mL/s}} = \text{Volume (mL)} \times 3,0\,\text{s}$$
   *Exemplo:* Para aplicar uma lâmina localizada de $50\,\text{mL}$ de água no substrato, a bomba deve ser acionada por exatamente $150\,\text{segundos}$ ($2\,\text{min e } 30\,\text{s}$).

---

## 7. Modularidade e Expansibilidade de Hardware

O sistema foi concebido sob princípios de engenharia de software embarcado para expansão plug-and-play de novos nós e sensores:

1. **Expansão de Microclima via Barramento I2C:**
   * Os pinos **GPIO21 (SDA)** e **GPIO22 (SCL)** permanecem reservados como barramento de instrumentação digital.
   * Permite inclusão imediata de sensores de alta precisão de temperatura e umidade relativa do ar (como **SHT31**, **BME280** ou **AHT20**) e sensores de luminosidade/PAR (**BH1750**).
2. **Topologia Multi-Zona em Escala (LoRa / ESP-NOW):**
   * Para múltiplos canteiros ou estufas sem fiação excessiva, o ESP32 principal atua como concentrador (*Gateway de Borda*).
   * Módulos escravos satélites de baixo consumo com sensores de solo comunicam-se via **ESP-NOW** (alcance local de até 150m em visada) ou **LoRa (SX1276/78)** para fazendas verticais ou áreas rurais extensas.

---

## 8. Requisitos de Design e Experiência do Usuário (App / Dashboard IIoT)

Para garantir alto valor agregado e viabilidade comercial como produto vendável, a camada de aplicação segue modernos padrões de design e arquitetura:

1. **Identidade Visual e Estética Agro-Tech:**
   * Interface moderna com suporte nativo a modo escuro (*Dark Mode*) e modo claro (*Light Mode*), tipografia técnica limpa (*Inter* ou *Geist*) e paleta semântica intuitiva (tons de verde para solo saudável, âmbar para alerta de seca e azul para fluxo hídrico).
2. **Gráficos e Visualizações em Tempo Real:**
   * Componentes dinâmicos e fluidos (utilizando bibliotecas como **ApexCharts** ou **ECharts**):
     - Gráficos de área com gradiente mostrando a curva de umidade volumétrica nas últimas 24h, 7 dias e 30 dias.
     - Medidores radiais (*Gauges*) com animação suave para tensão aplicada à bomba (0 a 9V), vazão em tempo real e nível de umidade do substrato.
     - Indicadores de pulso para status do enlace de comunicação e integridade dos nós de campo.
3. **Arquitetura Modular de Widgets (Frontend Escalável):**
   * Desenvolvido em componentes desacoplados (React / Next.js / Tailwind CSS). Cada nova zona de cultivo ou módulo de sensor adicionado na borda instancia automaticamente um cartão (*Widget Card*) no dashboard sem necessidade de refatoração do código frontend.
4. **Camada de Dados e Segurança Corporativa:**
   * Backend em **Supabase (PostgreSQL)** com suporte a autenticação baseada em funções (*Role-Based Access Control - RBAC*), separando permissões de *Visualizador*, *Operador de Irrigação* e *Administrador Geral*, com registro de auditoria (*Audit Logs*) de cada acionamento manual ou alteração de setpoint.

