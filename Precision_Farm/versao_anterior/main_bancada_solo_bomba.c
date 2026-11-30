#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <unistd.h>
#include <math.h>

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_adc/adc_oneshot.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

// SENSOR FORNECIDO PELO PROFESSOR DS18D21

// -----------------------------------------------------------------------------
// DEFINIÇÃO DE PINAGEM E HARDWARE
// -----------------------------------------------------------------------------
#define BOMBA_PWM_PIN       GPIO_NUM_25     // Saída PWM para o Gate do MOSFET (GPIO25)
#define POT_ADC_CHANNEL     ADC_CHANNEL_4   // Potenciômetro 10k no pino D32 (ADC1_CH4)
#define SENSOR_ADC_CHANNEL  ADC_CHANNEL_6   // Sensor de Umidade no pino GPIO34 (ADC1_CH6)

// -----------------------------------------------------------------------------
// CONSTANTES DE CALIBRAÇÃO DO SENSOR DE UMIDADE (DADOS COLETADOS NA BANCADA)
// -----------------------------------------------------------------------------
// Sensor capacitivo: maior umidade -> maior capacitância -> menor tensão / menor ADC
#define ADC_SOLO_SECO       3188.0f         // Leitura no ar / solo completamente seco = 0%
#define ADC_SOLO_MOLHADO    1282.0f         // Leitura em solo saturado / água = 100%

// -----------------------------------------------------------------------------
// LIMITES ELÉTRICOS E DE SEGURANÇA DO PWM (LEDC)
// -----------------------------------------------------------------------------
#define FONTE_TENSAO_V      5.0f           // Tensão da fonte externa conectada à bomba
#define BOMBA_TENSAO_MAX_V  5.0f            // Teto máximo de segurança (tensão nominal máxima da bombinha)
#define PWM_TIMER_BITS      LEDC_TIMER_10_BIT // Resolução de 10 bits (0 a 1023)
#define PWM_MAX_CONTAGEM    1023            // (2^10 - 1)
#define PWM_FREQ_HZ         5000            // 5 kHz de chaveamento
#define ZONA_MORTA_POT_V    0.05f           // Abaixo de 0.20V no potenciômetro, desliga a bomba (deadband)

// Duty Cycle máximo rígido para não exceder 9.0V com fonte de 19.0V (DutyMax = 9.0 / 19.0 = 47.37% -> 484 contagens)
#define DUTY_CYCLE_MAX_9V   1023
//((uint32_t)((BOMBA_TENSAO_MAX_V / FONTE_TENSAO_V) * PWM_MAX_CONTAGEM))

// -----------------------------------------------------------------------------
// DADOS CALIBRADOS DE VAZÃO DA BOMBA (MEDIDO EM BANCADA FÍSICA A 9.0V)
// -----------------------------------------------------------------------------
#define VAZAO_NOMINAL_LH    1.20f           // 1.2 Litros a cada 60 minutos (a 9.0V nominais)
#define VAZAO_NOMINAL_MLS   (1200.0f / 3600.0f) // 0.333 mL por segundo (1 mL a cada 3.0 s)

#define SAMPLES_OVERSAMPLING 16             // Filtro de média móvel analógica

// -----------------------------------------------------------------------------
// ESTRUTURA DE DADOS COMPARTILHADA ENTRE TASKS DO FREERTOS
// -----------------------------------------------------------------------------
typedef struct {
    // Sensor de solo
    int raw_solo;
    float tensao_solo_v;
    float umidade_pct;

    // Potenciômetro
    int raw_pot;
    float tensao_pot_v;
    float pot_pct;

    // Atuação da bomba
    float tensao_bomba_alvo_v;
    float duty_percent;
    uint32_t duty_contagem;
    bool bomba_ligada;
} dados_sistema_t;

static dados_sistema_t g_dados;
static SemaphoreHandle_t xMutexDados;
static adc_oneshot_unit_handle_t adc_handle;

// -----------------------------------------------------------------------------
// FUNÇÃO AUXILIAR: Leitura filtrada do ADC1
// -----------------------------------------------------------------------------
static int ler_adc_filtrado(adc_channel_t canal)
{
    int64_t soma = 0;
    for (int i = 0; i < SAMPLES_OVERSAMPLING; ++i) {
        int raw = 0;
        adc_oneshot_read(adc_handle, canal, &raw);
        soma += raw;
        usleep(1000);
    }
    return (int)(soma / SAMPLES_OVERSAMPLING);
}

// -----------------------------------------------------------------------------
// TASK FREERTOS: Leitura dos Sensores (Prioridade 3, Execução a cada 100 ms)
// -----------------------------------------------------------------------------
static void vTaskLeituraSensores(void *pvParameters)
{
    TickType_t xLastWakeTime = xTaskGetTickCount();
    const TickType_t xFrequency = pdMS_TO_TICKS(100);

    while (1) {
        int pot = ler_adc_filtrado(POT_ADC_CHANNEL);
        int solo = ler_adc_filtrado(SENSOR_ADC_CHANNEL);

        // Conversões do Potenciômetro
        float tensao_pot = (pot * 3.3f) / 4095.0f;
        float pot_pct = ((float)pot / 4095.0f) * 100.0f;
        float tensao_bomba_alvo = ((float)pot / 4095.0f) * BOMBA_TENSAO_MAX_V;

        // Conversões do Sensor de Solo (Calibração Linear Inversa)
        float tensao_solo = (solo * 3.3f) / 4095.0f;
        float umidade_calculada = ((ADC_SOLO_SECO - (float)solo) / (ADC_SOLO_SECO - ADC_SOLO_MOLHADO)) * 100.0f;

        // Trava entre 0% e 100%
        if (umidade_calculada < 0.0f) umidade_calculada = 0.0f;
        if (umidade_calculada > 100.0f) umidade_calculada = 100.0f;

        // Atualiza estado compartilhado com proteção de Mutex
        if (xSemaphoreTake(xMutexDados, pdMS_TO_TICKS(20)) == pdTRUE) {
            g_dados.raw_pot = pot;
            g_dados.tensao_pot_v = tensao_pot;
            g_dados.pot_pct = pot_pct;
            g_dados.tensao_bomba_alvo_v = tensao_bomba_alvo;

            g_dados.raw_solo = solo;
            g_dados.tensao_solo_v = tensao_solo;
            g_dados.umidade_pct = umidade_calculada;

            xSemaphoreGive(xMutexDados);
        }

        vTaskDelayUntil(&xLastWakeTime, xFrequency);
    }
}

// -----------------------------------------------------------------------------
// TASK FREERTOS: Controle de Potência da Bomba (Prioridade 4, Execução a cada 50 ms)
// -----------------------------------------------------------------------------
static void vTaskControleBomba(void *pvParameters)
{
    TickType_t xLastWakeTime = xTaskGetTickCount();
    const TickType_t xFrequency = pdMS_TO_TICKS(50);

    while (1) {
        float tensao_desejada = 0.0f;

        if (xSemaphoreTake(xMutexDados, pdMS_TO_TICKS(20)) == pdTRUE) {
            tensao_desejada = g_dados.tensao_bomba_alvo_v;
            xSemaphoreGive(xMutexDados);
        }

        uint32_t duty = 0;
        bool ligada = false;
        float duty_pct = 0.0f;

        // Zona morta para garantir desligamento total quando o potenciômetro estiver no início
        if (tensao_desejada > ZONA_MORTA_POT_V) {
            ligada = true;
            if (tensao_desejada > BOMBA_TENSAO_MAX_V) {
                tensao_desejada = BOMBA_TENSAO_MAX_V;
            }

            duty = (uint32_t)((tensao_desejada / FONTE_TENSAO_V) * PWM_MAX_CONTAGEM);
            if (duty > DUTY_CYCLE_MAX_9V) {
                duty = DUTY_CYCLE_MAX_9V;
            }
            duty_pct = (tensao_desejada / FONTE_TENSAO_V) * 100.0f;
        }

        // Aplica o PWM no hardware do ESP32
        ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
        ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);

        // Atualiza status do atuador
        if (xSemaphoreTake(xMutexDados, pdMS_TO_TICKS(20)) == pdTRUE) {
            g_dados.duty_contagem = duty;
            g_dados.duty_percent = duty_pct;
            g_dados.bomba_ligada = ligada;
            xSemaphoreGive(xMutexDados);
        }

        vTaskDelayUntil(&xLastWakeTime, xFrequency);
    }
}

// -----------------------------------------------------------------------------
// TASK FREERTOS: Telemetria Serial em Tempo Real (Prioridade 2, Execução a cada 400 ms)
// -----------------------------------------------------------------------------
static void vTaskTelemetriaSerial(void *pvParameters)
{
    TickType_t xLastWakeTime = xTaskGetTickCount();
    const TickType_t xFrequency = pdMS_TO_TICKS(400);

    while (1) {
        dados_sistema_t snap;

        if (xSemaphoreTake(xMutexDados, pdMS_TO_TICKS(50)) == pdTRUE) {
            snap = g_dados;
            xSemaphoreGive(xMutexDados);

            // Exibição em tempo real elegante e legível
            printf("[RTOS] Solo: %5.1f%% (ADC:%4d, %.2fV) | Pot D32: %4.1f%% (Alvo: %4.2fV) | Bomba GPIO25: %s",
                   snap.umidade_pct, snap.raw_solo, snap.tensao_solo_v,
                   snap.pot_pct, snap.tensao_bomba_alvo_v,
                   snap.bomba_ligada ? "LIGADA " : "DESLIG ");

            if (snap.bomba_ligada) {
                printf("(PWM Duty: %4.1f%% | %u/1023)\n", snap.duty_percent, (unsigned)snap.duty_contagem);
            } else {
                printf("(Repouso / 0V)\n");
            }
        }

        vTaskDelayUntil(&xLastWakeTime, xFrequency);
    }
}

// -----------------------------------------------------------------------------
// INICIALIZAÇÃO GERAL E LANÇAMENTO DAS TASKS
// -----------------------------------------------------------------------------
void app_main(void)
{
    printf("\n\n");
    printf("====================================================================\n");
    printf("      SISTEMA CIBERFISICO DE CULTIVO DE PRECISAO — FREERTOS         \n");
    printf("      ESP32 DevKit V1 | Monitoramento e Controle em Tempo Real      \n");
    printf("====================================================================\n");
    printf("Constantes de Calibracao de Solo Aplicadas:\n");
    printf("  0%% Umidade (Solo Seco / Ar):        %.0f ADC\n", ADC_SOLO_SECO);
    printf("  100%% Umidade (Solo Saturado):       %.0f ADC\n", ADC_SOLO_MOLHADO);
    printf("Parametros Hidrodinamicos da Bomba Calibrados:\n");
    printf("  Vazao Nominal a 9.0V:               %.1f L/h (%.3f mL/s | 1 mL a cada 3.0s)\n",
           VAZAO_NOMINAL_LH, VAZAO_NOMINAL_MLS);
    printf("Controle do Atuador:\n");
    printf("  Potenciometro D32 -> Ajusta de 0.0V ate 9.0V (Trava maxima)\n");
    printf("  Gire o potenciometro para iniciar a bomba na tensao desejada.\n");
    printf("  Gire para o minimo (zero) para desarmar a bomba.\n");
    printf("====================================================================\n\n");

    // 1. Cria Mutex para proteção de dados compartilhados
    xMutexDados = xSemaphoreCreateMutex();
    configASSERT(xMutexDados != NULL);

    // 2. Configura Pino PWM (GPIO25) com pull-down interno de segurança
    gpio_set_direction(BOMBA_PWM_PIN, GPIO_MODE_OUTPUT);
    gpio_set_pull_mode(BOMBA_PWM_PIN, GPIO_PULLDOWN_ONLY);
    gpio_set_level(BOMBA_PWM_PIN, 0);

    // 3. Configura LEDC (Timer 0, Canal 0, 10 bits, 5 kHz)
    ledc_timer_config_t timer_cfg = {
        .speed_mode       = LEDC_LOW_SPEED_MODE,
        .timer_num        = LEDC_TIMER_0,
        .duty_resolution  = PWM_TIMER_BITS,
        .freq_hz          = PWM_FREQ_HZ,
        .clk_cfg          = LEDC_AUTO_CLK
    };
    ESP_ERROR_CHECK(ledc_timer_config(&timer_cfg));

    ledc_channel_config_t chan_cfg = {
        .speed_mode     = LEDC_LOW_SPEED_MODE,
        .channel        = LEDC_CHANNEL_0,
        .timer_sel      = LEDC_TIMER_0,
        .intr_type      = LEDC_INTR_DISABLE,
        .gpio_num       = BOMBA_PWM_PIN,
        .duty           = 0,
        .hpoint         = 0
    };
    ESP_ERROR_CHECK(ledc_channel_config(&chan_cfg));

    // 4. Configura ADC1 (Canal 4: Potenciômetro D32 | Canal 6: Sensor de Solo GPIO34)
    const adc_oneshot_unit_init_cfg_t init_cfg = {.unit_id = ADC_UNIT_1};
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&init_cfg, &adc_handle));

    const adc_oneshot_chan_cfg_t chan_adc_cfg = {
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_12,
    };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc_handle, POT_ADC_CHANNEL, &chan_adc_cfg));
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc_handle, SENSOR_ADC_CHANNEL, &chan_adc_cfg));

    // 5. Criação das Tasks no FreeRTOS
    // Task de Leitura de Sensores: Prioridade 3
    xTaskCreatePinnedToCore(vTaskLeituraSensores, "task_sensores", 3072, NULL, 3, NULL, 1);

    // Task de Controle da Bomba: Prioridade 4 (Tempo real de atuação)
    xTaskCreatePinnedToCore(vTaskControleBomba, "task_bomba", 3072, NULL, 4, NULL, 1);

    // Task de Telemetria Serial: Prioridade 2 (Core 0 para não disputar tempo real do Core 1)
    xTaskCreatePinnedToCore(vTaskTelemetriaSerial, "task_serial", 4096, NULL, 2, NULL, 0);

    // A função app_main encerra seu próprio fluxo; as tasks continuam rodando no escalonador FreeRTOS
    vTaskDelete(NULL);
}
