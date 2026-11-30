# Componente principal do controlador de cultivo.
# O driver 1-Wire (espressif/onewire_bus) vem do gerenciador de componentes,
# declarado em idf_component.yml.

idf_component_register(
    SRCS
        main.c
        base_tempo.c
        lcd_hd44780.c
        sensor_temperatura.c
        configuracao.c
        tarefa_sensores.c
        tarefa_controle.c
        tarefa_ihm.c
        tarefa_telemetria.c
    INCLUDE_DIRS .
    PRIV_REQUIRES esp_adc esp_driver_gpio esp_driver_ledc esp_driver_gptimer nvs_flash
)
