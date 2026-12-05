idf_component_register(
    SRCS "airplay_software_provider.c"
    INCLUDE_DIRS "include"
    REQUIRES airplay_identity_port airplay_pairing_store airplay_control
             ed25519 esp_common esp_hw_support log mbedtls nvs_flash
)

foreach(height 192 240 288 384)
    carplay_embed_binary(${COMPONENT_LIB} "assets/info_${height}.plist")
endforeach()
