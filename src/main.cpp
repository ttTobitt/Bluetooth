#include <Arduino.h>
#include <BluetoothA2DPSink.h>
#include <AudioTools.h>
#include <Adafruit_SSD1306.h>
#include <SPI.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <TJpg_Decoder.h>







//Stand 09.01.2025:
//Code für Drehencoder fertig für test, keine zeit mehr für test heute, nächste woche gehts weiter.
//Lautstärke anzeigen (ende von loop) funktioniert auch noch nicht












BluetoothA2DPSink a2dp_sink;

#define SKIP_FWD 12 // 16
#define SKIP_BWD 13 // 33
#define PAUSE 14    // 32
#define VOLUP 16
#define VOLDOWN 4
#define POWER_T 15 // 0
#define ENC_CLK 22 // CLK
#define ENC_DT 21  // DATA      Drehencoder
#define SW 19      // Taster
#define DebounceT 500
#define SCREEN_WIDTH 128
#define SCREEN_HEIGHT 32

volatile int volume = 50;     // Startlautstärke
const int VOLUME_MIN = 0;
const int VOLUME_MAX = 100;

volatile int lastCLKState;


static const int VOL_STEP = 20;        // % pro Raster
static const int EDGES_PER_DETENT = 2; // Flanken pro Raster
static volatile int8_t encDelta = 0;
static int encAccum = 0;

Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, -1); //(Width,Height, ka und OLED_RESET)

volatile bool POWER_state = true;
unsigned long starttime_Power = 0;

volatile bool musicpaused = false;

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
void VolumeEncoder();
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

    Wire.begin(SDA, SCL);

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

    lastCLKState = digitalRead(ENC_CLK);

    attachInterrupt(
        digitalPinToInterrupt(ENC_CLK),
        encoderISR,
        CHANGE);

    delay(1000);
    // eigentlich alle PULLDOWN bzw UP können entfernt werden weil david hat eh gmacht
    pinMode(POWER_T, INPUT);
    pinMode(SKIP_FWD, INPUT);
    pinMode(SKIP_BWD, INPUT);
    pinMode(PAUSE, INPUT);
    pinMode(ENC_CLK, INPUT_PULLUP);
    pinMode(ENC_DT, INPUT_PULLUP);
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

    static int lastVolume = -1;

    if (volume != lastVolume)
    {
        Serial.print("Lautstärke: ");
        Serial.println(volume);
        lastVolume = volume;
    }

        PowerMutebutton();
        Pausebutton();
        Forwardbutton();
        Backwardbutton();
        // VolumeDownbutton();
        // VolumeUpbutton();
        VolumeEncoder();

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
            esp_sleep_enable_ext0_wakeup(GPIO_NUM_15, 0); // Wenn PIN LOW(0) aufwachen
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
    void VolumeEncoder()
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

        // nur EIN HTTP-Request pro loop
        /*if (deltaVol != 0) {
          int v = constrain(currentVolume + deltaVol, 0, 100);
          if (setVolumePercent(v)) {
            muted = (v == 0);
            if (v > 0) lastNonZeroVol = v;
            volumeShownUntilMs = millis() + VOL_OVERLAY_MS;
          }
        }
      */
    }
    void encoderISR()
    {
        int clkState = digitalRead(ENC_CLK);

        if (clkState != lastCLKState)
        {
            if (digitalRead(ENC_DT) != clkState)
            {
                volume++;
            }
            else
            {
                volume--;
            }

            // Begrenzen
            if (volume < VOLUME_MIN)
                volume = VOLUME_MIN;
            if (volume > VOLUME_MAX)
                volume = VOLUME_MAX;
        }

        lastCLKState = clkState;
    }
