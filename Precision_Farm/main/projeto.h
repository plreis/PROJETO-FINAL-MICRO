/*
 * =============================================================================
 *  projeto.h — Definições compartilhadas do Controlador de Cultivo (ESP32)
 * =============================================================================
 *
 *  Este arquivo reúne em um só lugar:
 *    1. a pinagem do ESP32;
 *    2. as constantes de hardware (calibração do solo, PWM da bomba, relés);
 *    3. os períodos de cada tarefa (todos derivados de UM temporizador de hardware);
 *    4. os tipos de dados que circulam pelas filas do FreeRTOS;
 *    5. as filas e as funções públicas de cada módulo.
 *
 *  Arquitetura (ver README):
 *
 *    GPTimer (200 us) ──► interrupção ──► passo do LCD + "tique" para cada tarefa
 *
 *    tarefa_solo ────────► fila_solo ───────────┐
 *    tarefa_temperatura ─► fila_temperatura ────┼──► tarefa_controle ──► bomba, R1, R2
 *    tarefa_botoes ──────► fila_botoes ──► tarefa_ihm ──► fila_comandos ┘
 *                                          │  └────────► fila_configuracao
 *                                          └──► LCD 16x2 (fila interna do driver)
 *    tarefa_controle ────► fila_estado ──► tarefa_ihm e tarefa_telemetria
 *
 *  Regra da disciplina: não usamos delay() nem millis(). Toda temporização vem da
 *  interrupção do GPTimer, que acorda as tarefas por notificação.
 * =============================================================================
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

// -----------------------------------------------------------------------------
// 1. PINAGEM (ESP32 DevKit V1 / WROOM-32)
// -----------------------------------------------------------------------------
// Sensor de umidade do solo: MESMO pino e canal usados na calibração de bancada.
#define SOLO_ADC_CANAL          ADC_CHANNEL_6   // GPIO34 = ADC1_CH6 (somente entrada)

#define PINO_BOMBA_PWM          GPIO_NUM_25     // SIG do módulo PWM (MOSFET) da bomba
#define PINO_SENSOR_TEMPERATURA GPIO_NUM_27     // DQ do DS1821 (1-Wire) + 4,7 kOhm para 3V3

#define PINO_RELE_EXAUSTOR      GPIO_NUM_26     // IN1 do módulo de relés (R1)
#define PINO_RELE_LUZ           GPIO_NUM_23     // IN2 do módulo de relés (R2)

#define PINO_BOTAO_MENU         GPIO_NUM_13     // botão 1 (esquerda)  — fecha para GND
#define PINO_BOTAO_MENOS        GPIO_NUM_14     // botão 2 (meio)      — fecha para GND
#define PINO_BOTAO_MAIS         GPIO_NUM_33     // botão 3 (direita)   — fecha para GND

// LCD 16x2 paralelo (HD44780) em modo de 4 bits. RW vai ao GND; D0–D3 ficam livres.
#define PINO_LCD_RS             GPIO_NUM_21
#define PINO_LCD_E              GPIO_NUM_22
#define PINO_LCD_D4             GPIO_NUM_18
#define PINO_LCD_D5             GPIO_NUM_19
#define PINO_LCD_D6             GPIO_NUM_16     // RX2 na serigrafia da DevKit V1
#define PINO_LCD_D7             GPIO_NUM_17     // TX2 na serigrafia da DevKit V1
#define LCD_COLUNAS             16

// -----------------------------------------------------------------------------
// 2. CONSTANTES DE HARDWARE
// -----------------------------------------------------------------------------
// Sensor capacitivo: mais água → maior capacitância → MENOR tensão → MENOR leitura.
#define SOLO_ADC_SECO_PADRAO    3188    // leitura no ar / solo seco  = 0 %   (ensaio de bancada)
#define SOLO_ADC_MOLHADO_PADRAO 1282    // leitura na água            = 100 % (ensaio de bancada)
#define SOLO_ADC_MINIMO_VALIDO  200     // abaixo disso: sonda sem alimentação ou em curto com GND
#define SOLO_ADC_MAXIMO_VALIDO  3900    // acima disso: fio de sinal aberto ou em curto com 3V3
#define SOLO_AMOSTRAS_MEDIA     16      // média móvel: 16 amostras x 10 ms = janela de 160 ms

// Bomba: PWM de 5 kHz com 10 bits (0 a 1023), igual ao firmware de bancada.
#define BOMBA_PWM_FREQUENCIA_HZ 5000
#define BOMBA_PWM_MAXIMO        1023
// Teto de segurança da potência. Fonte e bomba de 5 V → 100 %.
// Exemplo: bomba de 9 V em fonte de 19 V → 9/19 = 47 %.
#define BOMBA_POTENCIA_LIMITE_PCT 100

// Módulo de 2 relés SRD-05VDC-SL-C: a entrada IN aciona o relé em nível BAIXO.
#define RELE_NIVEL_LIGADO       0
#define RELE_NIVEL_DESLIGADO    1

// -----------------------------------------------------------------------------
// 3. BASE DE TEMPO (GPTimer) E PERÍODOS DAS TAREFAS
// -----------------------------------------------------------------------------
#define BASE_TEMPO_PERIODO_US   200     // interrupção a cada 200 us (5 kHz)
#define BASE_TEMPO_RESOLUCAO_MS 10      // os períodos das tarefas são múltiplos de 10 ms

#define PERIODO_SOLO_MS         10      // uma amostra do ADC a cada 10 ms
#define PERIODO_BOTOES_MS       10      // varredura dos botões a cada 10 ms
#define PERIODO_TEMPERATURA_MS  250     // máquina de estados do DS1821
#define PERIODO_CONTROLE_MS     100     // decisões de rega, exaustão e luz
#define PERIODO_IHM_MS          50      // atualização do display e tratamento de teclas
#define PERIODO_TELEMETRIA_MS   1000    // uma linha CSV por segundo na serial

// -----------------------------------------------------------------------------
// 4. TIPOS QUE CIRCULAM PELAS FILAS
// -----------------------------------------------------------------------------
// Leitura do solo publicada pela tarefa_solo (fila "caixa de correio" de 1 posição).
typedef struct {
    int   adc_media;        // média móvel das últimas 16 conversões (0–4095)
    float umidade_pct;      // umidade relativa do substrato (0–100 %)
    bool  valida;           // false quando o ADC está fora da faixa física da sonda
} leitura_solo_t;

typedef enum {
    SENSOR_AUSENTE = 0,     // nenhum dispositivo respondeu no barramento 1-Wire
    SENSOR_DS1821,          // sensor real da caixa (1 °C de resolução)
    SENSOR_DS18B20,         // usado apenas pelo simulador Wokwi (não existe DS1821 lá)
} modelo_sensor_t;

typedef struct {
    float           celsius;
    bool            valida;
    modelo_sensor_t modelo;
} leitura_temperatura_t;

// Modo de cada saída. O valor numérico também é o índice do texto mostrado no LCD.
typedef enum {
    MODO_AUTOMATICO = 0,    // o controle decide
    MODO_DESLIGADO  = 1,    // forçado desligado
    MODO_LIGADO     = 2,    // forçado ligado (não disponível para a bomba)
} modo_saida_t;

// Configuração ajustável pelo painel. Todos os campos são int16_t para que o menu
// trate qualquer item da mesma forma. Gravada na memória flash (NVS).
#define CONFIGURACAO_VERSAO 1
typedef struct {
    int16_t versao;
    int16_t rega_liga_pct;        // inicia a rega abaixo desta umidade (limiar de rega)
    int16_t rega_desliga_pct;     // interrompe a rega acima desta umidade
    int16_t bomba_potencia_pct;   // duty cycle do PWM durante a rega
    int16_t rega_pulso_s;         // duração máxima de cada pulso de rega
    int16_t rega_pausa_s;         // pausa para a água infiltrar antes de medir de novo
    int16_t bomba_vazao_ml_min;   // vazão medida com a bomba a 100 % (estimativa de volume)
    int16_t exaustor_liga_c;      // liga a exaustão a partir desta temperatura
    int16_t exaustor_desliga_c;   // desliga a exaustão abaixo desta temperatura (histerese)
    int16_t luz_horas;            // fotoperíodo: horas de luz a cada 24 h (18 vega, 12 flora)
    int16_t modo_bomba;           // modo_saida_t (AUTOMATICO ou DESLIGADO)
    int16_t modo_exaustor;        // modo_saida_t
    int16_t modo_luz;             // modo_saida_t
    int16_t solo_adc_seco;        // calibração: leitura do ADC para 0 %
    int16_t solo_adc_molhado;     // calibração: leitura do ADC para 100 %
    int16_t demonstracao;         // 1 = relógio da luz acelerado (1 h do ciclo = 10 s)
} configuracao_t;

typedef enum {
    REGA_AGUARDANDO = 0,    // monitorando a umidade
    REGA_REGANDO,           // bomba ligada durante um pulso
    REGA_INFILTRANDO,       // bomba desligada esperando a água se distribuir
    REGA_BLOQUEADA,         // vários pulsos sem efeito: reservatório vazio ou sonda fora da terra
} estado_rega_t;

// Situação das saídas publicada pela tarefa_controle.
typedef struct {
    estado_rega_t estado_rega;
    bool          rega_manual;            // pulso pedido pelo usuário (botões − e +)
    uint16_t      rega_segundos;          // tempo restante do pulso ou da pausa
    uint8_t       bomba_pct;              // 0 = bomba desligada
    bool          exaustor_ligado;
    bool          luz_ligada;
    uint16_t      luz_minutos_para_trocar;// minutos do ciclo até acender/apagar
    float         agua_ml;                // volume estimado aplicado desde a partida
} estado_atuadores_t;

// Os três botões formam um código de 3 bits: 2^3 = 8 combinações (ver README).
#define BOTAO_MENU   (1u << 0)
#define BOTAO_MENOS  (1u << 1)
#define BOTAO_MAIS   (1u << 2)
#define BOTOES_TODOS (BOTAO_MENU | BOTAO_MENOS | BOTAO_MAIS)

typedef struct {
    uint8_t combinacao;     // OR dos botões pressionados juntos
} evento_botao_t;

// Pedidos da IHM para a tarefa de controle.
typedef enum {
    COMANDO_REGA_MANUAL,            // um pulso de rega agora (também libera o bloqueio)
    COMANDO_REINICIAR_CICLO_LUZ,    // o ciclo de luz recomeça agora, com a luz acesa
} comando_t;

// -----------------------------------------------------------------------------
// 5. FILAS (criadas em main.c) E FUNÇÕES DE CADA MÓDULO
// -----------------------------------------------------------------------------
extern QueueHandle_t fila_solo;          // leitura_solo_t        (1 posição, sobrescrita)
extern QueueHandle_t fila_temperatura;   // leitura_temperatura_t (1 posição, sobrescrita)
extern QueueHandle_t fila_configuracao;  // configuracao_t        (1 posição, sobrescrita)
extern QueueHandle_t fila_estado;        // estado_atuadores_t    (1 posição, sobrescrita)
extern QueueHandle_t fila_botoes;        // evento_botao_t        (fila de eventos)
extern QueueHandle_t fila_comandos;      // comando_t             (fila de eventos)

// base_tempo.c
void     base_tempo_agendar(TaskHandle_t tarefa, uint32_t periodo_ms);
void     base_tempo_iniciar(void);
uint32_t base_tempo_aguardar(void);

// lcd_hd44780.c
void lcd_iniciar(void);
void lcd_escrever_linha(uint8_t linha, const char *texto);
void lcd_passo_da_interrupcao(BaseType_t *acordar_tarefa);

// sensor_temperatura.c
esp_err_t       temperatura_iniciar_barramento(void);
modelo_sensor_t temperatura_identificar(void);
esp_err_t       temperatura_iniciar_conversao(modelo_sensor_t modelo);
esp_err_t       temperatura_ler(modelo_sensor_t modelo, float *celsius);

// configuracao.c
void     configuracao_iniciar_memoria(void);
void     configuracao_padrao(configuracao_t *cfg);
void     configuracao_carregar(configuracao_t *cfg);
void     configuracao_salvar(const configuracao_t *cfg);
void     configuracao_corrigir(configuracao_t *cfg);
uint32_t ciclo_luz_carregar(void);
void     ciclo_luz_salvar(uint32_t segundos_do_ciclo);

// Tarefas
void tarefa_solo(void *parametro);
void tarefa_temperatura(void *parametro);
void tarefa_botoes(void *parametro);
void tarefa_ihm(void *parametro);
void tarefa_controle(void *parametro);
void tarefa_telemetria(void *parametro);
