/*
 * =============================================================================
 *  tarefa_sensores.c — Aquisição da umidade do solo e da temperatura do ar
 * =============================================================================
 *
 *  tarefa_solo        a cada 10 ms lê 1 amostra do ADC (GPIO34), mantém a média
 *                     móvel de 16 amostras e publica em fila_solo a cada 100 ms.
 *
 *  tarefa_temperatura a cada 250 ms avança a máquina de estados do DS1821:
 *                     IDENTIFICAR ─► CONVERTER ─► AGUARDAR (1,25 s) ─► ler e publicar
 *                     Durante a conversão a tarefa fica bloqueada. Nada de espera ativa.
 * =============================================================================
 */
#include "esp_log.h"
#include "projeto.h"

static const char *TAG = "sensores";

// -----------------------------------------------------------------------------
// Converte a leitura do ADC em umidade (%) pela reta de calibração:
//   seco (ADC alto) = 0 %   ...   molhado (ADC baixo) = 100 %
// -----------------------------------------------------------------------------
static float calcular_umidade(int adc, const configuracao_t *cfg)
{
    float seco    = (float)cfg->solo_adc_seco;
    float molhado = (float)cfg->solo_adc_molhado;
    float umidade = ((seco - (float)adc) / (seco - molhado)) * 100.0f;

    if (umidade < 0.0f)   umidade = 0.0f;
    if (umidade > 100.0f) umidade = 100.0f;
    return umidade;
}

void tarefa_solo(void *parametro)
{
    // ADC1, 12 bits, atenuação de 12 dB: a MESMA configuração da calibração.
    adc_oneshot_unit_handle_t adc = NULL;
    const adc_oneshot_unit_init_cfg_t unidade = { .unit_id = ADC_UNIT_1 };
    ESP_ERROR_CHECK(adc_oneshot_new_unit(&unidade, &adc));

    const adc_oneshot_chan_cfg_t canal = {
        .atten    = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_12,
    };
    ESP_ERROR_CHECK(adc_oneshot_config_channel(adc, SOLO_ADC_CANAL, &canal));

    // Média móvel: vetor circular de 16 amostras e soma acumulada.
    int amostras[SOLO_AMOSTRAS_MEDIA] = { 0 };
    int indice = 0;
    int preenchidas = 0;
    int soma = 0;
    int ciclos_ate_publicar = 0;

    while (1) {
        base_tempo_aguardar();                       // acorda a cada 10 ms

        int bruto = 0;
        if (adc_oneshot_read(adc, SOLO_ADC_CANAL, &bruto) != ESP_OK) {
            continue;
        }

        soma -= amostras[indice];                    // retira a amostra mais antiga
        amostras[indice] = bruto;                    // guarda a nova
        soma += bruto;
        indice = (indice + 1) % SOLO_AMOSTRAS_MEDIA;
        if (preenchidas < SOLO_AMOSTRAS_MEDIA) {
            preenchidas++;
        }

        ciclos_ate_publicar++;
        if (ciclos_ate_publicar < 10) {              // publica a cada 10 x 10 ms = 100 ms
            continue;
        }
        ciclos_ate_publicar = 0;

        configuracao_t cfg;
        xQueuePeek(fila_configuracao, &cfg, 0);      // consulta sem retirar da fila

        leitura_solo_t leitura;
        leitura.adc_media   = soma / preenchidas;
        leitura.valida      = leitura.adc_media >= SOLO_ADC_MINIMO_VALIDO &&
                              leitura.adc_media <= SOLO_ADC_MAXIMO_VALIDO;
        leitura.umidade_pct = calcular_umidade(leitura.adc_media, &cfg);

        xQueueOverwrite(fila_solo, &leitura);        // a fila guarda sempre o valor mais novo
    }
}

// -----------------------------------------------------------------------------
// Temperatura do ar (DS1821)
// -----------------------------------------------------------------------------
#define TEMPERATURA_TIQUES_CONVERSAO  5   // 5 x 250 ms = 1,25 s (> 1,0 s máximo do DS1821)
#define TEMPERATURA_TIQUES_NOVA_BUSCA 8   // sem sensor: procura de novo a cada 2 s
#define TEMPERATURA_FALHAS_TOLERADAS  3   // leituras seguidas com erro antes de invalidar

typedef enum {
    PASSO_IDENTIFICAR,
    PASSO_CONVERTER,
    PASSO_AGUARDAR,
} passo_temperatura_t;

void tarefa_temperatura(void *parametro)
{
    leitura_temperatura_t leitura = { .celsius = 0.0f, .valida = false, .modelo = SENSOR_AUSENTE };
    passo_temperatura_t passo = PASSO_IDENTIFICAR;
    int espera = 0;
    int falhas = 0;

    if (temperatura_iniciar_barramento() != ESP_OK) {
        ESP_LOGE(TAG, "Não foi possível criar o barramento 1-Wire no GPIO%d", PINO_SENSOR_TEMPERATURA);
    }

    while (1) {
        base_tempo_aguardar();                       // acorda a cada 250 ms

        switch (passo) {
        case PASSO_IDENTIFICAR:
            if (espera > 0) {
                espera--;
                break;
            }
            leitura.modelo = temperatura_identificar();
            if (leitura.modelo == SENSOR_AUSENTE) {
                leitura.valida = false;
                xQueueOverwrite(fila_temperatura, &leitura);
                espera = TEMPERATURA_TIQUES_NOVA_BUSCA;
            } else {
                ESP_LOGI(TAG, "Sensor encontrado: %s",
                         leitura.modelo == SENSOR_DS1821 ? "DS1821" : "DS18B20 (simulador)");
                falhas = 0;
                passo = PASSO_CONVERTER;
            }
            break;

        case PASSO_CONVERTER:
            if (temperatura_iniciar_conversao(leitura.modelo) == ESP_OK) {
                espera = TEMPERATURA_TIQUES_CONVERSAO;
                passo = PASSO_AGUARDAR;
            } else {
                falhas++;
            }
            break;

        case PASSO_AGUARDAR:
            espera--;
            if (espera > 0) {
                break;                               // conversão ainda em andamento
            }
            float celsius;
            if (temperatura_ler(leitura.modelo, &celsius) == ESP_OK) {
                leitura.celsius = celsius;
                leitura.valida  = true;
                falhas = 0;
                xQueueOverwrite(fila_temperatura, &leitura);
            } else {
                falhas++;
            }
            passo = PASSO_CONVERTER;                 // próxima medição
            break;
        }

        // Sensor desconectado ou com erro repetido: invalida e volta a procurar.
        if (falhas >= TEMPERATURA_FALHAS_TOLERADAS) {
            ESP_LOGW(TAG, "Sensor de temperatura não responde");
            leitura.valida = false;
            leitura.modelo = SENSOR_AUSENTE;
            xQueueOverwrite(fila_temperatura, &leitura);
            falhas = 0;
            espera = TEMPERATURA_TIQUES_NOVA_BUSCA;
            passo = PASSO_IDENTIFICAR;
        }
    }
}
