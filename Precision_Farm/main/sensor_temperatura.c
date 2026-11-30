/*
 * =============================================================================
 *  sensor_temperatura.c — DS1821 no barramento 1-Wire (GPIO27)
 * =============================================================================
 *
 *  O barramento 1-Wire é gerado pelo periférico RMT do ESP32 (componente
 *  espressif/onewire_bus). O RMT produz os pulsos de microssegundos em hardware,
 *  então o firmware não precisa de espera ativa.
 *
 *  DS1821 (folha de dados Maxim, tabela 4). O DS1821 NÃO tem código ROM. Os
 *  comandos de função vêm logo depois do pulso de reset/presença:
 *
 *    reset ─► EEh (Start Convert T)       inicia a conversão (máx. 1 s)
 *    reset ─► AAh (Read Temperature)      lê 1 byte, complemento de 2, 1 °C/bit
 *    reset ─► ACh (Read Status)           lê o registrador de status/configuração
 *
 *  Registrador de status: DONE | 1 | NVB | THF | TLF | T/R | POL | 1SHOT
 *  O bit 6 vale sempre 1. Usamos isso para reconhecer o DS1821.
 *
 *  No simulador Wokwi não existe DS1821, só o DS18B20. Se o DS1821 não
 *  responder, testamos o protocolo do DS18B20 (Skip ROM + Read Scratchpad com
 *  CRC). Assim o MESMO firmware roda na caixa e no simulador.
 *
 *  Este módulo só lê o DS1821. Nunca grava a EEPROM (TH, TL, status).
 * =============================================================================
 */
#include "onewire_bus.h"
#include "onewire_crc.h"
#include "projeto.h"

// Comandos do DS1821
#define DS1821_INICIAR_CONVERSAO  0xEE
#define DS1821_LER_TEMPERATURA    0xAA
#define DS1821_LER_STATUS         0xAC
#define DS1821_BIT_FIXO_STATUS    0x40    // bit 6 do status: sempre 1

// Comandos do DS18B20 (somente para o simulador)
#define DS18B20_PULAR_ROM         0xCC
#define DS18B20_CONVERTER         0x44
#define DS18B20_LER_MEMORIA       0xBE
#define DS18B20_TAMANHO_MEMORIA   9       // 8 bytes + CRC

static onewire_bus_handle_t barramento = NULL;

// -----------------------------------------------------------------------------
// Cria o barramento 1-Wire no pino do sensor usando o periférico RMT.
// -----------------------------------------------------------------------------
esp_err_t temperatura_iniciar_barramento(void)
{
    const onewire_bus_config_t configuracao = {
        .bus_gpio_num = PINO_SENSOR_TEMPERATURA,
        .flags = {
            .en_pull_up = true,   // reforço interno; o resistor externo de 4,7 kOhm é obrigatório
        },
    };
    const onewire_bus_rmt_config_t configuracao_rmt = {
        .max_rx_bytes = 10,       // maior leitura: 9 bytes do DS18B20
    };
    return onewire_new_bus_rmt(&configuracao, &configuracao_rmt, &barramento);
}

// -----------------------------------------------------------------------------
// Uma transação completa: reset + presença, envio de comandos e leitura opcional.
// Retorna ESP_ERR_NOT_FOUND se nenhum sensor responder ao reset.
// -----------------------------------------------------------------------------
static esp_err_t transacao(const uint8_t *comandos, uint8_t quantidade_comandos,
                           uint8_t *resposta, size_t tamanho_resposta)
{
    if (barramento == NULL) {
        return ESP_ERR_INVALID_STATE;
    }

    esp_err_t erro = onewire_bus_reset(barramento);
    if (erro != ESP_OK) {
        return erro;
    }

    erro = onewire_bus_write_bytes(barramento, comandos, quantidade_comandos);
    if (erro != ESP_OK || tamanho_resposta == 0) {
        return erro;
    }

    return onewire_bus_read_bytes(barramento, resposta, tamanho_resposta);
}

// Lê a memória do DS18B20 e confere o CRC. Usada só no simulador.
static esp_err_t ds18b20_ler_memoria(uint8_t memoria[DS18B20_TAMANHO_MEMORIA])
{
    const uint8_t comandos[] = { DS18B20_PULAR_ROM, DS18B20_LER_MEMORIA };
    esp_err_t erro = transacao(comandos, sizeof(comandos), memoria, DS18B20_TAMANHO_MEMORIA);
    if (erro != ESP_OK) {
        return erro;
    }
    if (onewire_crc8(0, memoria, DS18B20_TAMANHO_MEMORIA - 1) != memoria[DS18B20_TAMANHO_MEMORIA - 1]) {
        return ESP_ERR_INVALID_CRC;
    }
    return ESP_OK;
}

// -----------------------------------------------------------------------------
// Descobre qual sensor está no barramento.
//   1. Envia Read Status (ACh). O DS1821 responde com o bit 6 em 1.
//      Um DS18B20 não reconhece ACh e o barramento fica em 0xFF.
//   2. Se ninguém respondeu, testa o DS18B20 pela leitura da memória com CRC.
// Nenhum comando desconhecido chega ao DS1821.
// -----------------------------------------------------------------------------
modelo_sensor_t temperatura_identificar(void)
{
    const uint8_t comando = DS1821_LER_STATUS;
    uint8_t status = 0xFF;

    if (transacao(&comando, 1, &status, 1) != ESP_OK) {
        return SENSOR_AUSENTE;
    }
    if (status != 0xFF && (status & DS1821_BIT_FIXO_STATUS)) {
        return SENSOR_DS1821;
    }

    uint8_t memoria[DS18B20_TAMANHO_MEMORIA];
    if (ds18b20_ler_memoria(memoria) == ESP_OK) {
        return SENSOR_DS18B20;
    }
    return SENSOR_AUSENTE;
}

// -----------------------------------------------------------------------------
// Inicia uma conversão. O resultado fica pronto em até 1 s (DS1821) ou 750 ms
// (DS18B20). Quem chama decide quando voltar para ler.
// -----------------------------------------------------------------------------
esp_err_t temperatura_iniciar_conversao(modelo_sensor_t modelo)
{
    if (modelo == SENSOR_DS1821) {
        const uint8_t comando = DS1821_INICIAR_CONVERSAO;
        return transacao(&comando, 1, NULL, 0);
    }
    if (modelo == SENSOR_DS18B20) {
        const uint8_t comandos[] = { DS18B20_PULAR_ROM, DS18B20_CONVERTER };
        return transacao(comandos, sizeof(comandos), NULL, 0);
    }
    return ESP_ERR_NOT_FOUND;
}

// -----------------------------------------------------------------------------
// Lê a última conversão concluída e devolve em °C.
// -----------------------------------------------------------------------------
esp_err_t temperatura_ler(modelo_sensor_t modelo, float *celsius)
{
    if (modelo == SENSOR_DS1821) {
        const uint8_t comando = DS1821_LER_TEMPERATURA;
        uint8_t bruto = 0;
        esp_err_t erro = transacao(&comando, 1, &bruto, 1);
        if (erro != ESP_OK) {
            return erro;
        }
        int8_t graus = (int8_t)bruto;           // complemento de 2: 0xFF = -1 °C
        if (graus < -55 || graus > 125) {       // fora da faixa da folha de dados
            return ESP_ERR_INVALID_RESPONSE;
        }
        *celsius = (float)graus;
        return ESP_OK;
    }

    if (modelo == SENSOR_DS18B20) {
        uint8_t memoria[DS18B20_TAMANHO_MEMORIA];
        esp_err_t erro = ds18b20_ler_memoria(memoria);
        if (erro != ESP_OK) {
            return erro;
        }
        int16_t bruto = (int16_t)((memoria[1] << 8) | memoria[0]);
        *celsius = bruto / 16.0f;               // 12 bits: 1/16 °C por unidade
        return ESP_OK;
    }

    return ESP_ERR_NOT_FOUND;
}
