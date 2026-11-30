/*
 * =============================================================================
 *  configuracao.c — Valores padrão e gravação da configuração na flash (NVS)
 * =============================================================================
 *
 *  A configuração ajustada no painel continua valendo depois de uma queda de
 *  energia. Fica gravada na partição NVS (Non-Volatile Storage) do ESP32.
 *  Também guardamos a posição do ciclo de luz, para o fotoperíodo continuar de
 *  onde parou depois de um corte.
 * =============================================================================
 */
#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "projeto.h"

static const char *TAG = "configuracao";

#define NVS_ESPACO       "cultivo"
#define NVS_CHAVE_CONFIG "config"
#define NVS_CHAVE_CICLO  "ciclo_luz"

#define SEGUNDOS_POR_DIA 86400u

// Prepara a partição NVS. Se ela estiver cheia ou for de outra versão, apaga e recria.
void configuracao_iniciar_memoria(void)
{
    esp_err_t erro = nvs_flash_init();
    if (erro == ESP_ERR_NVS_NO_FREE_PAGES || erro == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        erro = nvs_flash_init();
    }
    ESP_ERROR_CHECK(erro);
}

// -----------------------------------------------------------------------------
// Valores de fábrica. Podem ser alterados pelo painel e restaurados segurando
// os três botões por 3 segundos.
// -----------------------------------------------------------------------------
void configuracao_padrao(configuracao_t *cfg)
{
    *cfg = (configuracao_t){
        .versao             = CONFIGURACAO_VERSAO,
        .rega_liga_pct      = 40,
        .rega_desliga_pct   = 55,
        .bomba_potencia_pct = 80,
        .rega_pulso_s       = 10,
        .rega_pausa_s       = 60,
        .bomba_vazao_ml_min = 20,      // 1,2 L/h medidos na bancada
        .exaustor_liga_c    = 30,
        .exaustor_desliga_c = 28,
        .luz_horas          = 18,      // vegetativo (18 h de luz / 6 h de escuro)
        .modo_bomba         = MODO_AUTOMATICO,
        .modo_exaustor      = MODO_AUTOMATICO,
        .modo_luz           = MODO_AUTOMATICO,
        .solo_adc_seco      = SOLO_ADC_SECO_PADRAO,
        .solo_adc_molhado   = SOLO_ADC_MOLHADO_PADRAO,
        .demonstracao       = 0,
    };
}

// -----------------------------------------------------------------------------
// Mantém a coerência entre campos relacionados:
//   - a rega só para ACIMA do ponto em que começa;
//   - a exaustão só desliga ABAIXO do ponto em que liga (histerese);
//   - na calibração, "seco" tem leitura maior que "molhado".
// -----------------------------------------------------------------------------
void configuracao_corrigir(configuracao_t *cfg)
{
    if (cfg->rega_desliga_pct <= cfg->rega_liga_pct) {
        cfg->rega_desliga_pct = cfg->rega_liga_pct + 1;
    }
    if (cfg->exaustor_desliga_c >= cfg->exaustor_liga_c) {
        cfg->exaustor_desliga_c = cfg->exaustor_liga_c - 1;
    }
    if (cfg->solo_adc_seco < cfg->solo_adc_molhado + 100) {
        cfg->solo_adc_seco    = SOLO_ADC_SECO_PADRAO;
        cfg->solo_adc_molhado = SOLO_ADC_MOLHADO_PADRAO;
    }
    if (cfg->bomba_potencia_pct > BOMBA_POTENCIA_LIMITE_PCT) {
        cfg->bomba_potencia_pct = BOMBA_POTENCIA_LIMITE_PCT;
    }
    // Modos fora da faixa (memória corrompida) voltam para AUTOMÁTICO.
    if (cfg->modo_bomba < MODO_AUTOMATICO || cfg->modo_bomba > MODO_DESLIGADO) {
        cfg->modo_bomba = MODO_AUTOMATICO;          // a bomba não tem modo LIGADO
    }
    if (cfg->modo_exaustor < MODO_AUTOMATICO || cfg->modo_exaustor > MODO_LIGADO) {
        cfg->modo_exaustor = MODO_AUTOMATICO;
    }
    if (cfg->modo_luz < MODO_AUTOMATICO || cfg->modo_luz > MODO_LIGADO) {
        cfg->modo_luz = MODO_AUTOMATICO;
    }
    cfg->demonstracao = cfg->demonstracao ? 1 : 0;
}

// Lê a configuração da flash. Se não houver nada gravado, usa os valores de fábrica.
void configuracao_carregar(configuracao_t *cfg)
{
    configuracao_padrao(cfg);

    nvs_handle_t memoria;
    if (nvs_open(NVS_ESPACO, NVS_READONLY, &memoria) != ESP_OK) {
        ESP_LOGI(TAG, "Nenhuma configuração gravada; usando valores de fábrica");
        return;
    }

    configuracao_t lida;
    size_t tamanho = sizeof(lida);
    if (nvs_get_blob(memoria, NVS_CHAVE_CONFIG, &lida, &tamanho) == ESP_OK &&
        tamanho == sizeof(lida) && lida.versao == CONFIGURACAO_VERSAO) {
        *cfg = lida;
        configuracao_corrigir(cfg);
        ESP_LOGI(TAG, "Configuração carregada da flash");
    }
    nvs_close(memoria);
}

void configuracao_salvar(const configuracao_t *cfg)
{
    nvs_handle_t memoria;
    esp_err_t erro = nvs_open(NVS_ESPACO, NVS_READWRITE, &memoria);
    if (erro == ESP_OK) {
        erro = nvs_set_blob(memoria, NVS_CHAVE_CONFIG, cfg, sizeof(*cfg));
        if (erro == ESP_OK) {
            erro = nvs_commit(memoria);
        }
        nvs_close(memoria);
    }
    if (erro != ESP_OK) {
        ESP_LOGE(TAG, "Falha ao gravar configuração: %s", esp_err_to_name(erro));
    }
}

uint32_t ciclo_luz_carregar(void)
{
    uint32_t segundos = 0;
    nvs_handle_t memoria;
    if (nvs_open(NVS_ESPACO, NVS_READONLY, &memoria) == ESP_OK) {
        nvs_get_u32(memoria, NVS_CHAVE_CICLO, &segundos);
        nvs_close(memoria);
    }
    return segundos % SEGUNDOS_POR_DIA;
}

void ciclo_luz_salvar(uint32_t segundos_do_ciclo)
{
    nvs_handle_t memoria;
    if (nvs_open(NVS_ESPACO, NVS_READWRITE, &memoria) == ESP_OK) {
        nvs_set_u32(memoria, NVS_CHAVE_CICLO, segundos_do_ciclo);
        nvs_commit(memoria);
        nvs_close(memoria);
    }
}
