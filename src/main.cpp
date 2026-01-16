#include <Arduino.h>
#include <BluetoothA2DPSink.h>
#include <AudioTools.h>
#include <Adafruit_SSD1306.h>
#include <SPI.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <TJpg_Decoder.h>

// Stand 16.01.2025:
// Drehencoder geht GARNICHT

BluetoothA2DPSink a2dp_sink;

#define SKIP_FWD 16
#define SKIP_BWD 33
#define PAUSE 32
#define VOLUP 27
#define VOLDOWN 4
#define POWER_T 17
#define I2C_SDA 21
#define I2C_SCL 22 // für Bildschirm
#define ENC_CLK 18 // CLK
#define ENC_DT 26  // DATA      Drehencoder
#define SW 19      // Taster
#define DebounceT 500
#define DEBOUNCE_ENC 2000 // 2 ms für encoder
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 32

Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1); //(Width,Height, ka und OLED_RESET)

volatile bool POWER_state = true;
unsigned long starttime_Power = 0;

volatile bool musicpaused = false;

volatile int8_t encDelta = 0; // Schritte seit letztem Loop
volatile uint8_t lastState = 0;
volatile unsigned long lastStepTime = 0; // Zeitstempel für Entprellen für encoder
static int encAccum = 0;
static const int EDGES_PER_DETENT = 2; // Flanken pro Raster

volatile int volume = 50; // Startlautstärke
const int VOLUME_MIN = 0;
const int VOLUME_MAX = 99;
const int VOL_STEP = 5; // Änderung pro Schritt

String currentTitle = "";
String currentArtist = "";
String currentAlbum = "";
uint16_t scrollOffsetT = 0;
float scrollIndexT = 0;
uint16_t scrollOffsetAr = 0;
float scrollIndexAr = 0;
uint16_t scrollOffsetAl = 0;
float scrollIndexAl = 0;

void avrc_rn_play_pos_callback(uint32_t play_pos)
{
    Serial.printf("Play position is %d (%d seconds)\n", play_pos, (int)round(play_pos / 1000.0));
}
void avrc_rn_playstatus_callback(esp_avrc_playback_stat_t playback)
{
    switch (playback)
    {
    case esp_avrc_playback_stat_t::ESP_AVRC_PLAYBACK_STOPPED:
        // Serial.println("Stopped.");
        break;
    case esp_avrc_playback_stat_t::ESP_AVRC_PLAYBACK_PLAYING:
        // Serial.println("Playing.");
        musicpaused = false;
        break;
    case esp_avrc_playback_stat_t::ESP_AVRC_PLAYBACK_PAUSED:
        // Serial.println("Paused.");
        musicpaused = true;
        break;
    case esp_avrc_playback_stat_t::ESP_AVRC_PLAYBACK_FWD_SEEK:
        // Serial.println("Forward seek.");
        break;
    case esp_avrc_playback_stat_t::ESP_AVRC_PLAYBACK_REV_SEEK:
        // Serial.println("Reverse seek.");
        break;
    case esp_avrc_playback_stat_t::ESP_AVRC_PLAYBACK_ERROR:
        // Serial.println("Error.");
        break;
    default:
        Serial.printf("Got unknown playback status %d\n", playback);
    }
}
void avrc_rn_track_change_callback(uint8_t *id)
{
    Serial.println("Track Change bits:");
    for (uint8_t i = 0; i < 8; i++)
    {
        Serial.printf("\tByte %d : 0x%x \n", i, id[i]);
    }
    // An example of how to project the pointer value directly as a uint8_t
    uint8_t track_change_flag = *id;
    Serial.printf("\tFlag value: %d\n", track_change_flag);
}

void PowerMutebutton();
void Pausebutton();
void Forwardbutton();
void Backwardbutton();
void encoderISR();
// void VolumeUpbutton();
// void VolumeDownbutton();

String utf8ToAscii(const char *utf8Str) // Ü Ä usw austauschen
{
    String result;
    while (*utf8Str)
    {
        unsigned char c = *utf8Str++;
        if (c < 128)
        {
            result += (char)c;
        }
        else if ((c & 0xE0) == 0xC0)
        {
            unsigned char c2 = *utf8Str++;
            unsigned char code = ((c & 0x1F) << 6) | (c2 & 0x3F);

            switch (code)
            {
            case 0xE4:
                result += "ae";
                break; // ä
            case 0xF6:
                result += "oe";
                break; // ö
            case 0xFC:
                result += "ue";
                break; // ü
            case 0xC4:
                result += "Ae";
                break; // Ä
            case 0xD6:
                result += "Oe";
                break; // Ö
            case 0xDC:
                result += "Ue";
                break; // Ü
            case 0xDF:
                result += "ss";
                break; // ß
            default:
                result += '?';
                break;
            }
        }
    }
    return result;
}

void avrc_metadata_callback(uint8_t attr_id, const uint8_t *attr_text)
{
    String text = utf8ToAscii((const char *)attr_text);

    if (attr_id == ESP_AVRC_MD_ATTR_TITLE)
        currentTitle = text;
    if (attr_id == ESP_AVRC_MD_ATTR_ARTIST)
        currentArtist = text;
    if (attr_id == ESP_AVRC_MD_ATTR_ALBUM)
        currentAlbum = text;
}

void setup()
{
    Serial.begin(115200);

    pinMode(I2C_SCL, INPUT_PULLUP);
    pinMode(I2C_SDA, INPUT_PULLUP);

    Wire.begin(I2C_SDA, I2C_SCL);

    display.begin(SSD1306_SWITCHCAPVCC, 0x3C);
    display.clearDisplay();
    display.setTextSize(1);
    display.setTextColor(SSD1306_WHITE);
    display.setCursor(0, 0);

    a2dp_sink.set_avrc_rn_playstatus_callback(avrc_rn_playstatus_callback);
    a2dp_sink.set_avrc_rn_play_pos_callback(avrc_rn_play_pos_callback);

    a2dp_sink.set_avrc_metadata_callback(avrc_metadata_callback);

    a2dp_sink.start("ESP_Speaker");

    // esp_avrc_ct_init(); // initialisiert AVRCP-Controller

    pinMode(ENC_CLK, INPUT_PULLUP);
    pinMode(ENC_DT, INPUT_PULLUP);

    lastState = (digitalRead(ENC_CLK) << 1) | digitalRead(ENC_DT);

    attachInterrupt(
        digitalPinToInterrupt(ENC_CLK),
        encoderISR,
        CHANGE);
    attachInterrupt(
        digitalPinToInterrupt(ENC_DT),
        encoderISR,
        CHANGE);

    delay(1000);
    // eigentlich alle PULLDOWN bzw UP können entfernt werden weil david hat eh gmacht
    pinMode(POWER_T, INPUT);
    pinMode(SKIP_FWD, INPUT);
    pinMode(SKIP_BWD, INPUT);
    pinMode(PAUSE, INPUT);
}

void loop()
{

    // waiting to connect...:
    while (!a2dp_sink.is_connected())
    {
        display.clearDisplay();
        display.setCursor(0, 16);
        display.println("Waiting to connect.");
        display.display();
        delay(500);
        display.clearDisplay();
        display.setCursor(0, 16);
        display.println("Waiting to connect..");
        display.display();
        delay(500);
        display.clearDisplay();
        display.setCursor(0, 16);
        display.println("Waiting to connect...");
        display.display();
        delay(500);
    }

    display.clearDisplay();

    noInterrupts();
    int8_t steps = encDelta;
    encDelta = 0;
    interrupts();

    static long lastPos = 0;

    if (steps != 0)
    {
        volume += steps;
        a2dp_sink.set_volume(volume); // Lautstärke Bluetooth
        display.setCursor(112, 16);
        display.println(volume);
        display.display();
    }

    PowerMutebutton();
    Pausebutton();
    Forwardbutton();
    Backwardbutton();
    // VolumeDownbutton();
    // VolumeUpbutton();

    int16_t xTitle, yTitle;
    int16_t xArtist, yArtist;
    int16_t xAlbum, yAlbum;
    uint16_t wTitle, hTitle;
    uint16_t wArtist, hArtist;
    uint16_t wAlbum, hAlbum;
    display.getTextBounds(currentTitle, 0, 0, &xTitle, &yTitle, &wTitle, &hTitle);
    display.getTextBounds(currentArtist, 0, 0, &xArtist, &yArtist, &wArtist, &hArtist);
    display.getTextBounds(currentAlbum, 0, 0, &xAlbum, &yAlbum, &wAlbum, &hAlbum);

    String TitleAnfang;
    String ArtistAnfang;
    String AlbumAnfang;

    if (wTitle > 100) // 20 zeichen pro zeile           wTitle ist in pixel aber richtig schlecht
    {

        TitleAnfang = currentTitle.substring(0, scrollIndexT);
        display.setCursor(-scrollOffsetT, 0);
        display.println(TitleAnfang);

        if (scrollIndexT <= 19.0f)
        {
            scrollIndexT = scrollIndexT + 0.5;
        }
        else if (scrollIndexT >= 19.0f)
        {
            scrollIndexT = scrollIndexT + 0.125;
            scrollOffsetT++;
            if (scrollOffsetT > wTitle + 100)
            {
                scrollOffsetT = 0;
                scrollIndexT = 0;
            }
        }
    }
    else
    {
        display.setCursor(0, 0);
        display.println(currentTitle);
        scrollOffsetT = 0;
        scrollIndexT = 0;
    }
    if (wArtist > 100)
    {

        ArtistAnfang = currentArtist.substring(0, scrollIndexAr);
        display.setCursor(-scrollOffsetAr, 8);
        display.println(ArtistAnfang);

        if (scrollIndexAr <= 19.0f)
        {
            scrollIndexAr = scrollIndexAr + 0.5;
        }
        else if (scrollIndexAr >= 19.0f)
        {
            scrollIndexAr = scrollIndexAr + 0.125;
            scrollOffsetAr++;
            if (scrollOffsetAr > wArtist + 100)
            {
                scrollOffsetAr = 0;
                scrollIndexAr = 0;
            }
        }
    }
    else
    {
        display.setCursor(0, 8);
        display.println(currentArtist);
        scrollOffsetAr = 0;
        scrollIndexAr = 0;
    }
    if (wAlbum > 100)
    {

        AlbumAnfang = currentAlbum.substring(0, scrollIndexAl);
        display.setCursor(-scrollOffsetAl, 16);
        display.println(AlbumAnfang);

        if (scrollIndexAl <= 19.0f)
        {
            scrollIndexAl = scrollIndexAl + 0.5;
        }
        else if (scrollIndexAl >= 19.0f)
        {
            scrollIndexAl = scrollIndexAl + 0.125;
            scrollOffsetAl++;
            if (scrollOffsetAl > wAlbum + 100)
            {
                scrollOffsetAl = 0;
                scrollIndexAl = 0;
            }
        }
    }
    else
    {
        display.setCursor(0, 16);
        display.println(currentAlbum);
        scrollOffsetAl = 0;
        scrollIndexAl = 0;
    }

    display.setCursor(112, 16);
    display.println(volume);
    display.display();
    delay(30);
}

void PowerMutebutton()
{
    static unsigned long starttime = 0;
    static bool laststate = HIGH;
    static unsigned long timer = 0;

    bool currentstate = digitalRead(POWER_T); // kein static damit immer neu intialisiert wird, dass der currentstate wirklich immer der CURRENTstate ist und nicht gleich bleibt

    if (laststate == LOW && millis() - starttime > DEBOUNCE_DELAY)
    {
        if (currentstate == LOW)
        {
            timer++;
            if (timer == 30)
            {
                POWER_state = false;
                timer = 0;
            }
        }
    }
    else if (currentstate == LOW && laststate == HIGH)
    {
        if (millis() - starttime > 1000) // stumm schalten
        {
            starttime = millis();
        }
    }
    if (laststate == HIGH)
    {
        timer = 0;
    }

    laststate = currentstate;
    if (!POWER_state)
    {
        display.clearDisplay();
        display.display();
        delay(10000);                                 // delay bis man den taster das nächste mal drücken kann weil man sonst gedrückt halten könnte und es immer hin und her springen würde
        esp_sleep_enable_ext0_wakeup(GPIO_NUM_17, 0); // Wenn PIN LOW(0) aufwachen
        esp_deep_sleep_start();
    }
}
void Pausebutton()
{
    static unsigned long starttime = 0;
    static bool laststate = HIGH;

    bool currentstate = digitalRead(PAUSE);

    if (currentstate == LOW && laststate == HIGH)
    {
        if (millis() - starttime > DebounceT)
        {

            if (!musicpaused)
            {
                a2dp_sink.pause();
                musicpaused = true;
            }
            else
            {
                a2dp_sink.play();
                musicpaused = false;
            }
        }

        starttime = millis();
    }
    laststate = currentstate;
}
void Forwardbutton()
{
    static unsigned long starttime = 0;
    static bool laststate = HIGH;

    bool currentstate = digitalRead(SKIP_FWD);

    if (currentstate == LOW && laststate == HIGH)
    {
        if (millis() - starttime > DebounceT)
        {
            a2dp_sink.next(); // Go to the next track
            starttime = millis();
        }
    }
    laststate = currentstate;
}
void Backwardbutton()
{
    static unsigned long starttime = 0;
    static bool laststate = HIGH;

    bool currentstate = digitalRead(SKIP_BWD);

    if (currentstate == LOW && laststate == HIGH)
    {
        if (millis() - starttime > DebounceT)
        {
            a2dp_sink.previous(); // Go to the previous track
            starttime = millis();
        }
    }
    laststate = currentstate;
}
/*void VolumeUpbutton()
{
    static unsigned long starttime = 0;
    static bool laststate = HIGH;

    bool currentstate = digitalRead(VOLUP);

    if (currentstate == LOW && laststate == HIGH)
    {
        if ((millis() - starttime > DebounceT) && volume <= 100)
        {
            a2dp_sink.volume_up();
            volume++;
            starttime = millis();
        }
    }
    laststate = currentstate;
}
void VolumeDownbutton()
{
    static unsigned long starttime = 0;
    static bool laststate = HIGH;

    bool currentstate = digitalRead(VOLDOWN);

    if (currentstate == LOW && laststate == HIGH)
    {
        if ((millis() - starttime > DebounceT) && volume >= 0)
        {
            a2dp_sink.volume_down();
            volume--;
            starttime = millis();
        }
    }
    laststate = currentstate;
}*/
void encoderISR()
{

    int d = encDelta; // Änderungen seit letztem Loop holen
    encDelta = 0;
    encAccum += d;

    int deltaVol = 0;


    // genug Flanken für eine „saubere“ Rastung?
    if (encAccum >= EDGES_PER_DETENT)
    {
        encAccum -= EDGES_PER_DETENT;
        deltaVol = +VOL_STEP;
    }
    else if (encAccum <= -EDGES_PER_DETENT)
    {
        encAccum += EDGES_PER_DETENT;
        deltaVol = -VOL_STEP;
    }

    Serial.println(deltaVol);

    /*
      // Encoder-Klick → Mute/Unmute
      if (fallingEdge(ENC_SW)) {
        if (!muted) {
          if (currentVolume > 0) {
            lastNonZeroVol = currentVolume;
          }
          if (setVolumePercent(0)) {
            muted = true;
            volumeShownUntilMs = millis() + VOL_OVERLAY_MS;
          }
        } else {
          int v = (lastNonZeroVol > 0) ? lastNonZeroVol : 50;
          if (setVolumePercent(v)) {
            muted = false;
            volumeShownUntilMs = millis() + VOL_OVERLAY_MS;
          }
        }
      }*/
}