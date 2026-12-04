#include "mp3_player.h"
#include "web_control.h"

#include <Arduino.h>
#include <HardwareSerial.h>
#include <DFRobotDFPlayerMini.h>

static HardwareSerial mp3Serial(MP3_UART_NUM);
static DFRobotDFPlayerMini player;

static volatile uint16_t s_track = 1;
static volatile uint16_t s_file_count = 0;
static volatile uint8_t s_volume = MP3_DEFAULT_VOLUME;
static volatile uint8_t s_playing = 0;
static volatile uint8_t s_started = 0;
static volatile uint8_t s_ready = 0;
static volatile uint8_t s_mode = MP3_DEFAULT_MODE;
/* DFPlayer 还没就绪时收到的播放请求，连接成功后补播 */
static volatile uint8_t s_pending_play = 0;
/* 切歌后给 DFPlayer 留出状态更新时间，避免旧曲号覆盖刚选中的曲目 */
static uint32_t s_track_command_ms = 0;

static const char *const s_mode_names[MP3_MODE_COUNT] = {
    "单曲循环",
    "顺序播放",
    "随机播放",
};

/*
 * 方案 C：使用 DFPlayer 自带的播放模式，不依赖曲目总数。
 *   单曲循环 -> enableLoop
 *   顺序播放 -> enableLoopAll
 *   随机播放 -> randomAll
 */
static void apply_mode(void)
{
    if (!s_ready) {
        return;
    }

    switch (s_mode) {
        case MP3_MODE_SINGLE:
            player.disableLoopAll();
            player.enableLoop();
            break;

        case MP3_MODE_SEQUENCE:
            player.disableLoop();
            player.enableLoopAll();
            break;

        case MP3_MODE_RANDOM:
            player.disableLoop();
            player.disableLoopAll();
            if (s_started) {
                player.randomAll();
                if (!s_playing) {
                    player.pause();
                }
            }
            break;

        default:
            break;
    }
}

static void play_track(uint32_t index)
{
    if (!s_ready) {
        return;
    }

    if (index < 1) {
        index = 1;
    }
    else if (index > 65535u) {
        index = 65535u;
    }

    s_track = (uint16_t)index;
    s_track_command_ms = millis();

#if MP3_USE_MP3_FOLDER
    player.playMp3Folder((int)index);
#else
    player.play((int)index);
#endif

    s_playing = 1;
    s_started = 1;
}

void mp3_player_play(void)
{
    if (!s_ready) {
        /* 初始化还没完成：先记住请求，连上后自动播放 */
        s_pending_play = 1;
        Serial.println("[MP3] not ready yet, play request queued");
        return;
    }

    if (!s_started) {
        if (s_mode == MP3_MODE_RANDOM) {
            player.randomAll();
            s_started = 1;
            s_playing = 1;
        }
        else {
            play_track(s_track);
        }
        return;
    }

    player.start();
    s_playing = 1;
}

void mp3_player_pause(void)
{
    if (!s_ready) {
        return;
    }

    s_pending_play = 0;
    player.pause();
    s_playing = 0;
}

void mp3_player_toggle(void)
{
    if (s_playing) {
        mp3_player_pause();
    }
    else {
        mp3_player_play();
    }
}

void mp3_player_next(void)
{
    if (!s_ready) {
        return;
    }

    if (!s_started) {
        mp3_player_play();
        return;
    }

    player.next();
    s_playing = 1;
}

void mp3_player_prev(void)
{
    if (!s_ready) {
        return;
    }

    if (!s_started) {
        mp3_player_play();
        return;
    }

    player.previous();
    s_playing = 1;
}

void mp3_player_select(uint32_t index)
{
    play_track(index);
}

void mp3_adjust_volume(int delta)
{
    int v = (int)s_volume + delta;

    if (v < 0) {
        v = 0;
    }
    else if (v > 30) {
        v = 30;
    }

    s_volume = (uint8_t)v;

    if (s_ready) {
        player.volume(s_volume);
    }
}

uint8_t mp3_player_volume(void)
{
    return s_volume;
}

uint8_t mp3_player_volume_percent(void)
{
    return (uint8_t)(((uint16_t)s_volume * 100u) / 30u);
}

uint8_t mp3_player_is_playing(void)
{
    return s_playing;
}

uint16_t mp3_player_track(void)
{
    return s_track;
}

uint16_t mp3_player_file_count(void)
{
    return s_file_count;
}

uint8_t mp3_player_mode(void)
{
    return s_mode;
}

/*
 * 初始化/重新连接 DFPlayer。
 * 冷启动时 DFPlayer 和 ESP32 同时上电，模块启动比 ESP32 慢，
 * 只调用一次 begin() 很容易超时失败，因此这里做多次重试。
 */
static bool mp3_connect(void)
{
    /* 运行中掉线重连：如果之前正在播放，连上后自动恢复 */
    if (s_ready && s_playing) {
        s_pending_play = 1;
    }

    s_ready = 0;

    for (int attempt = 1; attempt <= 5; attempt++) {
        Serial.printf("[MP3] connecting... (attempt %d)\n", attempt);

        if (player.begin(mp3Serial, true, true)) {
            /* 复位后模块还要一点时间挂载 TF 卡 */
            vTaskDelay(pdMS_TO_TICKS(1000));

            s_ready = 1;
            s_playing = 0;
            s_started = 0;
            s_track = 1;

            player.volume(s_volume);
            apply_mode();

            /* 读取文件总数，失败时多试几次（TF 卡挂载可能较慢） */
            for (int i = 0; i < 10; i++) {
                int count = player.readFileCounts(DFPLAYER_DEVICE_SD);
                if (count > 0) {
                    s_file_count = (uint16_t)count;
                    break;
                }
                vTaskDelay(pdMS_TO_TICKS(500));
            }

            Serial.printf("[MP3] DFPlayer ready, volume=%d, files=%d, mode=%s\n",
                          s_volume, (int)s_file_count, s_mode_names[s_mode]);

            /* 连上前收到过播放请求：现在补播 */
            if (s_pending_play) {
                s_pending_play = 0;
                mp3_player_play();
            }
            return true;
        }

        vTaskDelay(pdMS_TO_TICKS(1000));
    }

    Serial.println("[MP3] DFPlayer not found, will retry later");
    return false;
}

void mp3_player_task(void *args)
{
    (void)args;

    TickType_t wake_time = xTaskGetTickCount();
    const TickType_t delay_time = pdMS_TO_TICKS(10);

    web_control_t last_web_control;

    uint32_t last_track_poll_ms = 0;

    mp3Serial.begin(MP3_UART_BAUD, SERIAL_8N1,
                    MP3_UART_RX_PIN, MP3_UART_TX_PIN);

    /* 冷启动时等 DFPlayer 电源稳定、内部固件启动完成 */
    vTaskDelay(pdMS_TO_TICKS(1000));

    bool connected = mp3_connect();
    uint32_t last_retry_ms = millis();

    for (;;) {
        uint32_t now = millis();

        /* 未连接（冷启动失败或运行中掉线）时定期重连 */
        if (!connected) {
            if ((now - last_retry_ms) >= 5000) {
                last_retry_ms = now;
                connected = mp3_connect();
            }
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        /* 处理 DFPlayer 的 ACK/状态消息，避免发送队列被堵住 */
        if (s_ready) {
            while (player.available()) {
                player.readType();
                player.read();
            }
        }

        /*
         * 用模块返回的当前文件号更新“第 n 首”。
         * 该查询会等待模块反馈，最坏阻塞约 500ms，所以放在 MP3 任务里，
         * 并且 1 秒才查询一次。
         */
        if (s_ready && (now - last_track_poll_ms) >= 1000) {
            last_track_poll_ms = now;

            int n = player.readCurrentFileNumber(DFPLAYER_DEVICE_SD);
            if (n > 0 && n <= 65535) {
                /*
                 * DFPlayer 的当前曲目查询可能短暂返回切歌前的曲号。
                 * 在确认窗口内只接受与刚发送的目标曲目一致的反馈。
                 */
                if ((uint16_t)n == s_track ||
                    (millis() - s_track_command_ms) >= 2000) {
                    s_track = (uint16_t)n;
                }
            }
        }


        if (web_control.l1 && ! last_web_control.l1) {
            mp3_adjust_volume(+1);
        }
        if (web_control.l2 && ! last_web_control.l2) {
            mp3_adjust_volume(-1);
        }
        if (web_control.r1 && ! last_web_control.r1) {
            mp3_player_prev();
        }
        if (web_control.r2 && ! last_web_control.r2) {
            mp3_player_next();
        }
        if (web_control.start && ! last_web_control.start) {
            mp3_player_toggle();
        }
        if (web_control.select && ! last_web_control.select) {
            s_mode = (uint8_t)((s_mode + 1) % MP3_MODE_COUNT);
            apply_mode();
            Serial.printf("[MP3] mode: %s\n", s_mode_names[s_mode]);
        }

        if (web_control.l3 && ! last_web_control.l3) {
            mp3_player_select(MP3_L3_INDEX);
        }

        if (web_control.r3 && ! last_web_control.r3) {
            mp3_player_select(MP3_R3_INDEX);
        }
        if (web_control.square && ! last_web_control.square) {
            mp3_player_select(MP3_SQUARE_INDEX);
        }

        if (web_control.triangle && ! last_web_control.triangle) {
            mp3_player_select(MP3_TRIANGLE_INDEX);
        }

        last_web_control = web_control;

        vTaskDelayUntil(&wake_time, delay_time);
    }
}

/*
 * 播放测试：从第一首开始顺序播放，每 1 秒打印一次状态。
 * 该函数在 loop() 中被频繁调用，因此内部做成非阻塞 + 只初始化一次。
 */
void mp3_player_test(void)
{
    static uint8_t started = 0;
    static uint32_t start_ms = 0;
    static uint32_t last_print_ms = 0;
    static uint32_t last_ready_warn_ms = 0;
    static uint16_t last_track = 0;

    uint32_t now = millis();

    if (!started) {
        started = 1;
        start_ms = now;
        last_ready_warn_ms = now;
        last_print_ms = now - 1000; /* 首次进入立即打印一次 */
        Serial.println("[MP3][TEST] begin: sequential playback from track 1");
    }

    /* DFPlayer 未就绪：不要刷屏，每 3 秒提示一次 */
    if (!s_ready) {
        if ((now - last_ready_warn_ms) >= 3000) {
            last_ready_warn_ms = now;
            Serial.printf("[MP3][TEST] ERROR: DFPlayer not ready (waited %lus)\n",
                          (unsigned long)((now - start_ms) / 1000));
        }
        return;
    }

    /* 只启动一次：切到顺序播放并从第 1 首开始 */
    if (!s_started) {
        s_mode = MP3_MODE_SEQUENCE;
        apply_mode();
        play_track(1);
        Serial.printf("[MP3][TEST] play track 1, mode=%s, files=%u, volume=%u\n",
                      s_mode_names[s_mode], (unsigned)s_file_count, (unsigned)s_volume);
    }

    if ((now - last_print_ms) < 1000) {
        return;
    }
    last_print_ms = now;

    Serial.printf("[MP3][TEST] t=%lus track=%u/%u playing=%u volume=%u mode=%s\n",
                  (unsigned long)((now - start_ms) / 1000),
                  (unsigned)s_track,
                  (unsigned)s_file_count,
                  (unsigned)s_playing,
                  (unsigned)s_volume,
                  s_mode_names[s_mode]);

    /* 异常检查 */
    if (!s_playing) {
        Serial.println("[MP3][TEST] ERROR: player stopped unexpectedly");
    }
    if (s_file_count == 0) {
        Serial.println("[MP3][TEST] WARN: TF card file count unknown (0)");
    }
    else if (s_track < 1 || s_track > s_file_count) {
        Serial.printf("[MP3][TEST] ERROR: track %u out of range 1..%u\n",
                      (unsigned)s_track, (unsigned)s_file_count);
    }
    if (last_track != 0 && s_track != last_track) {
        Serial.printf("[MP3][TEST] track changed: %u -> %u\n",
                      (unsigned)last_track, (unsigned)s_track);
    }
    last_track = s_track;
}

void mp3_player_init(void)
{
    xTaskCreate(mp3_player_task, "mp3_player_task", 1024 * 4, NULL, 5, NULL);
}
