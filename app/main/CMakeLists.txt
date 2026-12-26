idf_component_register(
    SRCS "app_main.c" "shell.c" "voice.c" "audio.c" "link.c" "gfx.c" "font_data.c"
         "app_buddy.c" "app_music.c" "app_routine.c" "app_story.c"
         "app_pet.c" "app_silly.c" "app_wand.c" "app_phone.c" "app_robot.c" "app_order.c"
         "motion.c" "band.c" "app_egg.c" "app_fish.c" "app_cake.c" "app_marble.c" "app_band.c" "fx.c"
    INCLUDE_DIRS "."
    REQUIRES kode kode_screen
    PRIV_REQUIRES esp_http_client espressif__cjson
)
