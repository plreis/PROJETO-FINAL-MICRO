/*
 * =============================================================================
 *  lcd_hd44780.c — Driver do LCD 16x2 paralelo (HD44780) em modo de 4 bits
 * =============================================================================
 *
 *  O LCD exige tempos mínimos entre os sinais (pulso no pino E, 37 us por
 *  comando, 1,52 ms para limpar a tela). Em vez de esperar com delay, o driver
 *  usa uma FILA e a interrupção do GPTimer (a cada 200 us):
 *
 *    tarefa_ihm ──(bytes)──► fila_lcd ──► interrupção ──► pinos RS, E, D4..D7
 *
 *  A cada interrupção a máquina de estados abaixo executa UM passo:
 *
 *    LIVRE ─► coloca RS e meio byte alto ─► E=1 ─► E=0 ─► coloca meio byte baixo
 *          ─► E=1 ─► E=0 ─► ESPERA (n passos) ─► LIVRE
 *
 *  Cada passo dura 200 us, folga grande em relação aos tempos do HD44780.
 *  O pino RW fica ligado ao GND (somente escrita), então nunca lemos o LCD.
 * =============================================================================
 */
#include <string.h>

#include "projeto.h"

// Comandos do HD44780 (folha de dados, tabela 6)
#define LCD_LIMPAR              0x01
#define LCD_MODO_ENTRADA        0x06    // cursor avança para a direita
#define LCD_DISPLAY_DESLIGADO   0x08
#define LCD_DISPLAY_LIGADO      0x0C    // display ligado, cursor oculto
#define LCD_4BITS_2LINHAS       0x28    // interface de 4 bits, 2 linhas, fonte 5x8
#define LCD_ENDERECO_DDRAM      0x80    // + posição: linha 0 = 0x00, linha 1 = 0x40

#define LCD_TAMANHO_FILA        64      // cabe uma tela inteira (2 x 17 itens)

typedef enum {
    ITEM_COMANDO,       // byte de comando (RS = 0)
    ITEM_CARACTERE,     // byte de caractere (RS = 1)
    ITEM_MEIO_BYTE,     // só o meio byte alto, usado na inicialização
} tipo_item_lcd_t;

typedef struct {
    uint8_t valor;
    uint8_t tipo;       // tipo_item_lcd_t
    uint8_t espera;     // passos de 200 us a aguardar depois do envio
} item_lcd_t;

typedef enum {
    FASE_LIVRE,
    FASE_ALTO_SOBE_E,
    FASE_ALTO_DESCE_E,
    FASE_BAIXO_SOBE_E,
    FASE_BAIXO_DESCE_E,
    FASE_ESPERA,
} fase_lcd_t;

static QueueHandle_t fila_lcd = NULL;

// Variáveis usadas somente dentro da interrupção
static item_lcd_t item_atual;
static fase_lcd_t fase = FASE_LIVRE;
static uint8_t    espera_restante = 0;

// Coloca 4 bits nos pinos D4..D7
static void colocar_meio_byte(uint8_t meio_byte)
{
    gpio_set_level(PINO_LCD_D4, (meio_byte >> 0) & 1);
    gpio_set_level(PINO_LCD_D5, (meio_byte >> 1) & 1);
    gpio_set_level(PINO_LCD_D6, (meio_byte >> 2) & 1);
    gpio_set_level(PINO_LCD_D7, (meio_byte >> 3) & 1);
}

// -----------------------------------------------------------------------------
// Um passo da máquina de estados. Chamada pela interrupção do GPTimer.
// -----------------------------------------------------------------------------
void lcd_passo_da_interrupcao(BaseType_t *acordar_tarefa)
{
    if (fila_lcd == NULL) {
        return;
    }

    switch (fase) {
    case FASE_LIVRE:
        if (xQueueReceiveFromISR(fila_lcd, &item_atual, acordar_tarefa) == pdTRUE) {
            gpio_set_level(PINO_LCD_RS, item_atual.tipo == ITEM_CARACTERE);
            colocar_meio_byte(item_atual.valor >> 4);   // meio byte alto primeiro
            fase = FASE_ALTO_SOBE_E;
        }
        break;

    case FASE_ALTO_SOBE_E:
        gpio_set_level(PINO_LCD_E, 1);
        fase = FASE_ALTO_DESCE_E;
        break;

    case FASE_ALTO_DESCE_E:
        gpio_set_level(PINO_LCD_E, 0);                  // borda de descida: LCD lê D4..D7
        if (item_atual.tipo == ITEM_MEIO_BYTE) {
            espera_restante = item_atual.espera;
            fase = FASE_ESPERA;
        } else {
            colocar_meio_byte(item_atual.valor & 0x0F); // agora o meio byte baixo
            fase = FASE_BAIXO_SOBE_E;
        }
        break;

    case FASE_BAIXO_SOBE_E:
        gpio_set_level(PINO_LCD_E, 1);
        fase = FASE_BAIXO_DESCE_E;
        break;

    case FASE_BAIXO_DESCE_E:
        gpio_set_level(PINO_LCD_E, 0);
        espera_restante = item_atual.espera;
        fase = FASE_ESPERA;
        break;

    case FASE_ESPERA:
        if (espera_restante > 0) {
            espera_restante--;
        } else {
            fase = FASE_LIVRE;
        }
        break;
    }
}

// Coloca um item na fila. Se a fila estiver cheia, a tarefa espera no máximo
// 100 ms por espaço (bloqueio da fila, não é delay).
static void enviar_item(tipo_item_lcd_t tipo, uint8_t valor, uint8_t espera)
{
    const item_lcd_t item = { .valor = valor, .tipo = (uint8_t)tipo, .espera = espera };
    xQueueSend(fila_lcd, &item, pdMS_TO_TICKS(100));
}

// -----------------------------------------------------------------------------
// Configura os pinos, cria a fila e enfileira a sequência de inicialização.
// Os itens só são executados quando o GPTimer começar a rodar.
// -----------------------------------------------------------------------------
void lcd_iniciar(void)
{
    const gpio_config_t pinos = {
        .pin_bit_mask = (1ULL << PINO_LCD_RS) | (1ULL << PINO_LCD_E) |
                        (1ULL << PINO_LCD_D4) | (1ULL << PINO_LCD_D5) |
                        (1ULL << PINO_LCD_D6) | (1ULL << PINO_LCD_D7),
        .mode         = GPIO_MODE_OUTPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&pinos));
    gpio_set_level(PINO_LCD_E, 0);
    gpio_set_level(PINO_LCD_RS, 0);

    fila_lcd = xQueueCreate(LCD_TAMANHO_FILA, sizeof(item_lcd_t));
    configASSERT(fila_lcd != NULL);

    // Inicialização por instrução (folha de dados do HD44780, figura 24).
    // Funciona mesmo se o ESP32 reiniciar com o LCD já ligado em 4 bits.
    enviar_item(ITEM_MEIO_BYTE, 0x30, 25);  // modo 8 bits, espera 5 ms (> 4,1 ms)
    enviar_item(ITEM_MEIO_BYTE, 0x30, 1);   // repete, espera > 100 us
    enviar_item(ITEM_MEIO_BYTE, 0x30, 1);   // repete
    enviar_item(ITEM_MEIO_BYTE, 0x20, 1);   // passa para 4 bits
    enviar_item(ITEM_COMANDO, LCD_4BITS_2LINHAS, 0);
    enviar_item(ITEM_COMANDO, LCD_DISPLAY_DESLIGADO, 0);
    enviar_item(ITEM_COMANDO, LCD_LIMPAR, 10);          // espera 2 ms (> 1,52 ms)
    enviar_item(ITEM_COMANDO, LCD_MODO_ENTRADA, 0);
    enviar_item(ITEM_COMANDO, LCD_DISPLAY_LIGADO, 0);
}

// -----------------------------------------------------------------------------
// Escreve uma linha inteira (16 colunas). Textos curtos são completados com
// espaços e textos longos são cortados. Não usamos "limpar tela" para evitar
// que o display pisque.
// -----------------------------------------------------------------------------
void lcd_escrever_linha(uint8_t linha, const char *texto)
{
    enviar_item(ITEM_COMANDO, LCD_ENDERECO_DDRAM | (linha == 0 ? 0x00 : 0x40), 0);

    size_t tamanho = strlen(texto);
    for (int coluna = 0; coluna < LCD_COLUNAS; coluna++) {
        char caractere = (coluna < (int)tamanho) ? texto[coluna] : ' ';
        enviar_item(ITEM_CARACTERE, (uint8_t)caractere, 0);
    }
}
