#include "M5StickCPlus.h"
#include <Arduino.h> // Include this for randomSeed and random functions
#include <EEPROM.h> // for storing settings
#define VERSION "v1.0"

// Amber phosphor palette
#define AMBER_HI   0xFD60  // bright amber  — primary text & icon bodies
#define AMBER_MED  0xDB80  // medium amber  — accents & secondary elements
#define AMBER_DIM  0x8200  // dim amber     — separators, hints, markers
#define AMBER_DARK 0x40C0  // dark amber    — subtle/inactive elements
#define AMBER_BG   0x2060  // near-black    — bar background

// Timing & audio constants
#define DIT_BASE_MS       1200  // ms per dit at 1 WPM (PARIS standard)
#define SCREEN_TIMEOUT_MS 60000
#define SPLASH_DELAY_MS   2500
#define BEEP_TONE_HZ      400
#define BEEP_CORRECT_HZ   600
#define BEEP_WRONG_HZ     300

void openMenu(); // forward declaration

// Global state
unsigned long pause_start = 0;
bool beep = true;
bool screen_on = true;
bool at_reset_pending = false;
String decoded_text = "";
String mode_names[] = {"Keyer", "All Lessons", "One Lesson", "Echo", "Auto Trainer"};
// settings indices
#define S_WPM  0
#define S_BEEP 1
#define S_LESS 2
#define S_FARN 3  // Farnsworth WPM (0 = off, must be < S_WPM when enabled)

int settings[4] = {15, 1, 1, 0}; // wpm, beep, lesson, farnsworth
int dit_length          = DIT_BASE_MS / settings[S_WPM];
int letter_pause_length = 6  * dit_length;
int word_pause_length   = 10 * dit_length;
int farn_char_gap       = 3  * dit_length; // inter-character gap for playMorseCode
int farn_word_gap       = 7  * dit_length; // inter-word gap for playMorseCode

int mode = 0;




// Morse code array
String morsecode[50][2] = {
  {" ", " "}, {".----.", "'"}, {"-.--.-", ")"}, {"--..--", ","},
  {"-....-", "-"}, {".-.-.-", "."}, {"-..-.", "/"}, {"-----", "0"},
  {".----", "1"}, {"..---", "2"}, {"...--", "3"}, {"....-", "4"},
  {".....", "5"}, {"-....", "6"}, {"--...", "7"}, {"---..", "8"},
  {"----.", "9"}, {"---...", ":"}, {"-.-.-.", ";"}, {"..--..", "?"},
  {".-", "A"}, {"-...", "B"}, {"-.-.", "C"}, {"-..", "D"}, {".", "E"},
  {"..-.", "F"}, {"--.", "G"}, {"....", "H"}, {"..", "I"}, {".---", "J"},
  {"-.-", "K"}, {".-..", "L"}, {"--", "M"}, {"-.", "N"}, {"---", "O"},
  {".--.", "P"}, {"--.-", "Q"}, {".-.", "R"}, {"...", "S"}, {"-", "T"},
  {"..-", "U"}, {"...-", "V"}, {".--", "W"}, {"-..-", "X"}, {"-.--", "Y"},
  {"--..", "Z"}, {"-...-", "="}, {"..--.-", "_"}, {"........", "backspace"},{"-.--.","<kn>"}
};

// LCWO standard Koch order — 40 individual characters
const char* KOCH_CHARS[] = {
  "K","M","U","R","E","S","N","A","P","T",
  "L","W","I",".","J","Z","=","F","O","Y",
  ",","V","G","5","/","Q","9","2","H","3",
  "8","B","?","4","7","C","1","D","6","0","X"
};
const int KOCH_LESSON_COUNT = sizeof(KOCH_CHARS) / sizeof(KOCH_CHARS[0]); // 40








// Recomputes all timing from settings — call whenever WPM or Farnsworth changes
void updateTiming() {
  dit_length = DIT_BASE_MS / settings[S_WPM];

  int farn = settings[S_FARN];
  if (farn > 0 && farn < settings[S_WPM]) {
    // ARRL Farnsworth formula: gaps are stretched so effective WPM = farn
    int t_ms    = (300 * settings[S_WPM] - 186 * farn) * 1000
                  / (95 * settings[S_WPM] * farn);
    farn_char_gap       = 3 * t_ms;
    farn_word_gap       = 7 * t_ms;
    letter_pause_length = farn_char_gap;
    word_pause_length   = farn_word_gap;
  } else {
    farn_char_gap       = 3  * dit_length;
    farn_word_gap       = 7  * dit_length;
    letter_pause_length = 6  * dit_length; // 2× for keyer input tolerance
    word_pause_length   = 10 * dit_length;
  }
}

// Function to pad a string with spaces
String padString(String str, int maxChars) {
  int strLength = str.length();
  if (strLength >= maxChars) {
    return str.substring(strLength - maxChars);
  } else {
    String spaces = "";
    for (int i = 0; i < maxChars - strLength; i++) {
      spaces += " ";
    }
    return spaces + str;
  }
}

// Delay that can be cancelled by BtnB — returns true if interrupted
bool interruptibleDelay(unsigned long ms) {
  unsigned long start = millis();
  while (millis() - start < ms) {
    M5.update();
    if (M5.BtnB.wasPressed()) return true;
    delay(10);
  }
  return false;
}

void beepTone(int hz) {
  if (!beep) return;
  M5.Beep.tone(hz);
  delay(50);
  M5.Beep.tone(0);
}

String getMorsePattern(String ch) {
  for (int i = 0; i < 50; i++)
    if (morsecode[i][1] == ch) return morsecode[i][0];
  return "";
}

// Function to play — returns true if interrupted by BtnB
bool playMorseCode(String input) {
  for (int i = 0; i < input.length(); i++) {
    char currentChar = input.charAt(i);
    String morse = "";

    for (int j = 0; j < 50; j++) {
      if (morsecode[j][1].charAt(0) == currentChar) {
        morse = morsecode[j][0];
        break;
      }
    }

    for (int k = 0; k < morse.length(); k++) {
      M5.update();
      if (M5.BtnB.wasPressed()) return true;
      char symbol = morse.charAt(k);
      if (symbol == '.') {
        M5.Beep.tone(BEEP_TONE_HZ, dit_length);
        delay(dit_length);
        M5.Beep.tone(0);
        M5.Beep.update();
      } else if (symbol == '-') {
        M5.Beep.tone(BEEP_TONE_HZ, 3 * dit_length);
        delay(3 * dit_length);
        M5.Beep.tone(0);
        M5.Beep.update();
      }

      if (k < morse.length() - 1) {
        M5.update();
        if (M5.BtnB.wasPressed()) return true;
        delay(dit_length);
      }
    }

    if (i < input.length() - 1) {
      M5.update();
      if (M5.BtnB.wasPressed()) return true;
      delay(farn_char_gap);
    }
  }
  return interruptibleDelay(farn_word_gap);
}


//Function to print settings to screen
void print_status(){
  M5.Lcd.fillRect(0, 0, 135, 28, BLACK);
  M5.Lcd.setTextColor(AMBER_HI);
  M5.Lcd.setTextFont(2);
  M5.Lcd.setCursor(3, 6);
  M5.Lcd.print(mode_names[mode]);
  String wpmStr = String(settings[0]) + " WPM";
  M5.Lcd.drawRightString(wpmStr, 132, 6, 2);
  M5.Lcd.drawLine(0, 28, 135, 28, AMBER_DARK);
}



// Returns a random character from the given lesson (and optionally all prior lessons)
String getLessonChar(int lesson, bool cumulative) {
  String chars = "";
  if (cumulative) {
    for (int i = 0; i < lesson && i < KOCH_LESSON_COUNT; i++)
      chars += KOCH_CHARS[i];
  } else {
    if (lesson >= 1 && lesson <= KOCH_LESSON_COUNT)
      chars = KOCH_CHARS[lesson - 1];
  }
  if (chars.length() == 0) return "E"; // safe fallback
  return String(chars.charAt(random(chars.length())));
}


// Weighted random selection by badness² (higher badness = more likely chosen)
int autoSelectChar(int* badness, int count) {
  long total = 0;
  for (int i = 0; i < count; i++) total += (long)badness[i] * badness[i];
  if (total == 0) return random(count);
  long r = random(total);
  for (int i = 0; i < count; i++) {
    long w = (long)badness[i] * badness[i];
    if (r < w) return i;
    r -= w;
  }
  return count - 1;
}

// Horizontal bar per character: char label + filled bar showing mastery (0=unknown, 100=mastered)
// Scrolls to keep highlight visible. Bar area occupies y=30..150, separator at y=151.
void drawAutoTrainerBars(int* badness, int count, int highlight) {
  const int BY = 30, ROW_H = 10, MAX_ROWS = 12;
  const int BAR_X = 10, BAR_W = 123, BAR_H = 8;

  int visible = min(count, MAX_ROWS);
  int scroll  = 0;
  if (count > MAX_ROWS && highlight >= 0)
    scroll = constrain(highlight - MAX_ROWS / 2, 0, count - MAX_ROWS);

  M5.Lcd.fillRect(0, BY, 135, MAX_ROWS * ROW_H + 2, BLACK);

  for (int row = 0; row < visible; row++) {
    int i = scroll + row;
    int y = BY + row * ROW_H;

    // Mastery = inverse of badness. Color brightens as bar fills.
    uint16_t col = (i == highlight)  ? AMBER_HI  :
                   (badness[i] < 35) ? AMBER_HI  :  // mastered
                   (badness[i] < 65) ? AMBER_MED :  // learning
                                       AMBER_DIM;   // just started

    // Char label
    M5.Lcd.setTextFont(1);
    M5.Lcd.setTextColor(col);
    M5.Lcd.setCursor(1, y);
    M5.Lcd.print(KOCH_CHARS[i]);

    // Horizontal bar: empty = unknown, filled = mastered
    int fill = ((100 - badness[i]) * BAR_W) / 100;
    M5.Lcd.fillRect(BAR_X,        y, BAR_W, BAR_H, AMBER_BG);
    if (fill > 0)
      M5.Lcd.fillRect(BAR_X,      y, fill,  BAR_H, col);
    if (i == highlight)
      M5.Lcd.drawRect(BAR_X - 1, y - 1, BAR_W + 2, BAR_H + 2, AMBER_HI);
  }

  // Separator between bar area and input area
  M5.Lcd.drawLine(0, BY + MAX_ROWS * ROW_H + 1, 135, BY + MAX_ROWS * ROW_H + 1, AMBER_DARK);
}


void loadSettingsFromEEPROM() {
  int address = 0; // Start address to load the settings

  for (int i = 0; i < sizeof(settings) / sizeof(settings[0]); i++) {
    settings[i] = EEPROM.read(address);
    address++;
  }
}

void saveSettingsToEEPROM() {
  int address = 0; // Start address to save the settings

  for (int i = 0; i < sizeof(settings) / sizeof(settings[0]); i++) {
    EEPROM.write(address, settings[i]);
    address++;
  }

  EEPROM.commit();
}

// AT data layout: addr 4 = marker (0x47), 5 = at_lesson, 6-45 = badness[0-39], 46 = overall
void saveAutoTrainer(int at_lesson, int* badness, int overall) {
  EEPROM.write(4, 0x47);
  EEPROM.write(5, at_lesson);
  for (int i = 0; i < KOCH_LESSON_COUNT; i++) EEPROM.write(6 + i, badness[i]);
  EEPROM.write(46, overall);
  EEPROM.commit();
}

bool loadAutoTrainer(int* at_lesson, int* badness, int* overall) {
  if (EEPROM.read(4) != 0x47) return false;
  int al = EEPROM.read(5);
  if (al < 2 || al > KOCH_LESSON_COUNT) return false;
  *at_lesson = al;
  for (int i = 0; i < KOCH_LESSON_COUNT; i++) {
    int v = EEPROM.read(6 + i);
    badness[i] = (v > 100) ? 100 : v;
  }
  int ov = EEPROM.read(46);
  *overall = (ov > 100) ? 100 : ov;
  return true;
}

// Distinct feedback tones for Auto Trainer
void feedbackCorrect() {
  M5.Beep.tone(BEEP_CORRECT_HZ, 150);
  delay(150);
  M5.Beep.tone(0);
  M5.Beep.update();
}

void feedbackWrong() {
  for (int i = 0; i < 2; i++) {
    M5.Beep.tone(BEEP_WRONG_HZ, 80);
    delay(80);
    M5.Beep.tone(0);
    M5.Beep.update();
    if (i == 0) delay(70);
  }
}


void openSettingsMenu() {
  const int ITEM_WPM=0, ITEM_BEEP=1, ITEM_FARN=2, ITEM_RESET_AT=3, ITEM_EXIT=4;
  const int numItems = 5;
  int sel = 0, prevSel = -1;

  M5.Lcd.setTextFont(2);
  while (true) {
    M5.update();
    if (M5.BtnB.wasPressed()) {
      sel = (sel + 1) % numItems;
    } else if (M5.BtnA.wasPressed()) {
      if (sel == ITEM_WPM) {
        settings[S_WPM] = (settings[S_WPM] < 40) ? settings[S_WPM] + 1 : 5;
        if (settings[S_FARN] >= settings[S_WPM]) settings[S_FARN] = 0;
        updateTiming();
        prevSel = -1;
      } else if (sel == ITEM_BEEP) {
        settings[S_BEEP] = (settings[S_BEEP] == 0) ? 1 : 0;
        beep = (settings[S_BEEP] == 1);
        prevSel = -1;
      } else if (sel == ITEM_FARN) {
        if (settings[S_FARN] == 0) {
          settings[S_FARN] = min(5, settings[S_WPM] - 1);
        } else if (settings[S_FARN] < settings[S_WPM] - 1) {
          settings[S_FARN]++;
        } else {
          settings[S_FARN] = 0;
        }
        updateTiming();
        prevSel = -1;
      } else if (sel == ITEM_RESET_AT) {
        EEPROM.write(4, 0); // invalidate AT marker
        EEPROM.commit();
        at_reset_pending = true;
        M5.Lcd.fillScreen(BLACK);
        M5.Lcd.setTextColor(AMBER_HI);
        M5.Lcd.setTextFont(2);
        M5.Lcd.drawCentreString("Auto Trainer", 67, 90, 2);
        M5.Lcd.drawCentreString("progress cleared", 67, 115, 2);
        delay(1500);
        prevSel = -1;
      } else { // ITEM_EXIT
        saveSettingsToEEPROM();
        break;
      }
    }
    if (sel != prevSel) {
      M5.Lcd.fillScreen(BLACK);
      M5.Lcd.setTextColor(AMBER_HI);
      M5.Lcd.setCursor(0, 0);
      M5.Lcd.print(sel == ITEM_WPM      ? ">" : " "); M5.Lcd.print("WPM: ");          M5.Lcd.println(settings[S_WPM]);
      M5.Lcd.print(sel == ITEM_BEEP     ? ">" : " "); M5.Lcd.print("Beep: ");         M5.Lcd.println(settings[S_BEEP] ? "On" : "Off");
      M5.Lcd.print(sel == ITEM_FARN     ? ">" : " "); M5.Lcd.print("Farnsworth: ");
      if (settings[S_FARN] == 0) M5.Lcd.println("Off");
      else                       M5.Lcd.println(settings[S_FARN]);
      M5.Lcd.print(sel == ITEM_RESET_AT ? ">" : " "); M5.Lcd.println("Reset Auto Trainer");
      M5.Lcd.print(sel == ITEM_EXIT     ? ">" : " "); M5.Lcd.println("Exit Menu");
      prevSel = sel;
    }
  }
  delay(200);
}


void openLearnMenu() {
  const char* ref[][2] = {
    {"A",".-"},    {"B","-..."},  {"C","-.-."},  {"D","-.."},
    {"E","."},     {"F","..-."},  {"G","--."},   {"H","...."},
    {"I",".."},    {"J",".---"},  {"K","-.-"},   {"L",".-.."},
    {"M","--"},    {"N","-."},    {"O","---"},   {"P",".--."},
    {"Q","--.-"},  {"R",".-."},   {"S","..."},   {"T","-"},
    {"U","..-"},   {"V","...-"},  {"W",".--"},   {"X","-..-"},
    {"Y","-.--"},  {"Z","--.."},
    {"0","-----"}, {"1",".----"}, {"2","..---"}, {"3","...--"},
    {"4","....-"}, {"5","....."}, {"6","-...."},  {"7","--..."},
    {"8","---.."}, {"9","----."}
  };

  const char* qcodes[][2] = {
    {"QRZ", "who is calling"},
    {"QSL", "confirmed"},
    {"QTH", "my location"},
    {"QRP", "low power <5W"},
    {"QRO", "high power"},
    {"QRM", "interference"},
    {"QRN", "noise/static"},
    {"QSB", "fading signal"},
    {"QRS", "send slower"},
    {"QRQ", "send faster"},
    {"QRV", "I am ready"},
    {"QRT", "stopping tx"},
    {"QSY", "change freq"},
    {"QSO", "2-way contact"},
    {"QNI", "net check-in"},
  };

  const char* abbrevs[][2] = {
    {"CQ",   "calling all"},
    {"DE",   "from / I am"},
    {"K",    "over"},
    {"AR",   "end of msg"},
    {"SK",   "end contact"},
    {"73",   "best regards"},
    {"TU",   "thank you"},
    {"RST",  "signal report"},
    {"AGN",  "again/repeat"},
    {"BK",   "break in"},
    {"HW",   "how copy?"},
    {"WX",   "weather"},
    {"POTA", "parks on air"},
    {"SOTA", "summits/mtn"},
    {"ACTV", "activating"},
    {"EE",   "error/mistake"},
  };

  const int totalCharItems = 36;
  const int charsPerPage   = 20;
  const int charPages      = 2;
  const int totalPages     = charPages + 2; // + Q-codes + abbrevs
  int page = 0, prevPage = -1;

  while (true) {
    M5.update();
    if (M5.BtnA.wasPressed()) page = (page + 1) % totalPages;
    if (M5.BtnB.wasPressed()) break;

    if (page != prevPage) {
      M5.Lcd.fillScreen(BLACK);

      if (page < charPages) {
        M5.Lcd.setTextFont(2);
        int startIdx = page * charsPerPage;
        for (int row = 0; row < 10; row++) {
          int li = startIdx + row * 2;
          int ri = li + 1;
          if (li < totalCharItems) {
            M5.Lcd.setCursor(5, 5 + row * 20);
            M5.Lcd.setTextColor(AMBER_HI);
            M5.Lcd.print(ref[li][0]);
            M5.Lcd.setTextColor(AMBER_MED);
            M5.Lcd.print(" ");
            M5.Lcd.print(ref[li][1]);
          }
          if (ri < totalCharItems) {
            M5.Lcd.setCursor(70, 5 + row * 20);
            M5.Lcd.setTextColor(AMBER_HI);
            M5.Lcd.print(ref[ri][0]);
            M5.Lcd.setTextColor(AMBER_MED);
            M5.Lcd.print(" ");
            M5.Lcd.print(ref[ri][1]);
          }
        }
      } else {
        bool isQcodes       = (page == charPages);
        const char* (*list)[2] = isQcodes ? qcodes : abbrevs;
        int count           = isQcodes ? 15 : 16;
        const char* title   = isQcodes ? "Q-codes" : "Abbrev / POTA";

        M5.Lcd.setTextFont(2);
        M5.Lcd.setTextColor(AMBER_HI);
        M5.Lcd.drawCentreString(title, 67, 3, 2);
        M5.Lcd.drawLine(0, 20, 135, 20, AMBER_DARK);

        M5.Lcd.setTextFont(1);
        for (int i = 0; i < count; i++) {
          M5.Lcd.setCursor(3, 24 + i * 12);
          M5.Lcd.setTextColor(AMBER_HI);
          M5.Lcd.print(list[i][0]);
          int pad = 5 - (int)strlen(list[i][0]);
          for (int p = 0; p < pad; p++) M5.Lcd.print(" ");
          M5.Lcd.setTextColor(AMBER_MED);
          M5.Lcd.print(list[i][1]);
        }
      }

      M5.Lcd.setTextFont(1);
      M5.Lcd.setTextColor(AMBER_DIM);
      M5.Lcd.setCursor(5, 220);
      M5.Lcd.print("A:next  B:back  pg ");
      M5.Lcd.print(page + 1);
      M5.Lcd.print("/");
      M5.Lcd.print(totalPages);
      M5.Lcd.setTextColor(AMBER_HI);
      prevPage = page;
    }
  }
  M5.Lcd.fillScreen(BLACK);
  print_status();
}

// Submenu for Koch Trainer variants — returns chosen mode (1 or 2), or -1 for back
int openKochMenu() {
  const int ITEM_ALL = 0, ITEM_ONE = 1, ITEM_LESSON = 2, ITEM_BACK = 3;
  const int numItems = 4;
  int sel = 0, prevSel = -1;

  M5.Lcd.setTextFont(2);
  while (true) {
    M5.update();
    if (M5.BtnB.wasPressed()) {
      sel = (sel + 1) % numItems;
    } else if (M5.BtnA.wasPressed()) {
      if (sel == ITEM_ALL)    return 1;
      if (sel == ITEM_ONE)    return 2;
      if (sel == ITEM_BACK)   return -1;
      if (sel == ITEM_LESSON) {
        settings[2] = (settings[2] < KOCH_LESSON_COUNT) ? settings[2] + 1 : 1;
        saveSettingsToEEPROM();
        prevSel = -1;
        continue;
      }
    }
    if (sel != prevSel) {
      M5.Lcd.fillScreen(BLACK);
      M5.Lcd.setTextColor(AMBER_HI);
      M5.Lcd.setCursor(0, 0);
      const char* labels[] = { "All Lessons", "One Lesson", "", "Back" };
      for (int i = 0; i < numItems; i++) {
        M5.Lcd.print(i == sel ? ">" : " ");
        if (i == ITEM_LESSON) { M5.Lcd.print("Lesson: "); M5.Lcd.println(settings[2]); }
        else                  M5.Lcd.println(labels[i]);
      }
      prevSel = sel;
    }
  }
}

// 5×7 pixel-art bitmaps for digits 1–6.
// Each byte = one row; bit4 = leftmost pixel, bit0 = rightmost.
void drawMenuIcon(int item, String name, int total) {
  static const uint8_t DIGITS[6][7] = {
    { 0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E },  // 1
    { 0x0E, 0x11, 0x01, 0x06, 0x08, 0x10, 0x1F },  // 2
    { 0x0E, 0x11, 0x01, 0x06, 0x01, 0x11, 0x0E },  // 3
    { 0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02 },  // 4
    { 0x1F, 0x10, 0x10, 0x1E, 0x01, 0x01, 0x1E },  // 5
    { 0x0E, 0x10, 0x10, 0x1E, 0x11, 0x11, 0x0E },  // 6
  };

  // Cell size and grid origin — fills y=4..191, centred horizontally
  const int CW = 25, CH = 25, GAP = 2;
  const int ox = (135 - (5*CW + 4*GAP)) / 2;  // = 1
  const int oy = 4;

  M5.Lcd.fillScreen(BLACK);

  const uint8_t* d = DIGITS[item];
  for (int row = 0; row < 7; row++) {
    for (int col = 0; col < 5; col++) {
      bool on = (d[row] >> (4 - col)) & 1;
      int x = ox + col * (CW + GAP);
      int y = oy + row * (CH + GAP);
      M5.Lcd.fillRect(x, y, CW, CH, on ? AMBER_HI : AMBER_BG);
    }
  }

  // Counter bottom-right, label centred above it
  M5.Lcd.setTextFont(2);
  M5.Lcd.setTextColor(AMBER_HI);
  M5.Lcd.drawCentreString(name, 67, 205, 2);
  M5.Lcd.setTextColor(AMBER_DARK);
  M5.Lcd.drawRightString(String(item+1)+"/"+String(total), 133, 222, 2);
}

void openMenu() {
  const int numMenuItems = 6;
  String menuItems[] = {"Keyer", "Koch Lessons", "Echo", "Auto Trainer", "Morse Reference", "Settings"};
  int menuSelection = 0;
  int prevSelection = -1;

  while (true) {
    M5.update();
    if (M5.BtnB.wasPressed())
      menuSelection = (menuSelection + 1) % numMenuItems;
    else if (M5.BtnA.wasPressed()) {
      bool exit_menu = true;
      switch (menuSelection) {
        case 0: mode = 0; break;
        case 1: {
          int choice = openKochMenu();
          if (choice == -1) { prevSelection = -1; exit_menu = false; }
          else mode = choice;
          break;
        }
        case 2: mode = 3; break;
        case 3: mode = 4; break; // Auto Trainer
        case 4:
          openLearnMenu();
          prevSelection = -1;
          exit_menu = false;
          break;
        case 5:
          openSettingsMenu();
          prevSelection = -1;
          exit_menu = false;
          break;
      }
      if (exit_menu) {
        M5.Lcd.fillScreen(BLACK);
        print_status();
        M5.Axp.ScreenBreath(12);
        screen_on = true;
        pause_start = millis();
        break;
      }
    }
    if (menuSelection != prevSelection) {
      drawMenuIcon(menuSelection, menuItems[menuSelection], numMenuItems);
      prevSelection = menuSelection;
    }
  }
}


void print_decoded_text(String decoded_text){
    M5.Lcd.fillRect(0, 135, 135, 105, BLACK);
    decoded_text = padString(decoded_text, 16);
    M5.Lcd.setTextColor(AMBER_HI);
    M5.Lcd.setTextFont(2);
    M5.Lcd.setCursor(3, 140);
    M5.Lcd.print(decoded_text);
}


String buttonKey(int yBase = 30) {
  static String prev_word_cw = "";
  static String word_cw = "";
  static unsigned long symbol_start = 0;
  static int letter_pause_count = 0;
  static int word_pause_count   = 0;

  if (M5.BtnA.wasPressed()) {
    symbol_start = millis();
    if (beep) {
      M5.Beep.tone(BEEP_TONE_HZ);
      M5.Beep.setVolume(10);
      M5.Beep.update();
    }
  }

  if (M5.BtnA.wasReleased()) {
    word_cw += ((millis() - symbol_start) <= 2 * dit_length) ? "." : "-";
    pause_start = millis();
    letter_pause_count = 0;
    word_pause_count   = 0;
    M5.Beep.setVolume(0);
    M5.Beep.tone(0);
    M5.Beep.update();
    M5.Lcd.fillRect(0, yBase + 35, 135, 12, BLACK);
  }

  // Progress bar while key is held — bright in dit zone, medium past threshold
  if (M5.BtnA.isPressed() && symbol_start > 0) {
    unsigned long elapsed = millis() - symbol_start;
    unsigned long maxDisplay = 6UL * dit_length; // full dah (3T) sits at 50%, extra room beyond
    const int bx = 2, by = yBase + 35, bw = 131, bh = 12;
    const int threshX = bw / 3; // threshold (2T) sits at 1/3 of 6T max
    int fillW = (elapsed >= maxDisplay) ? bw : (int)(elapsed * bw / maxDisplay);

    M5.Lcd.fillRect(bx, by, bw, bh, AMBER_BG);              // dark background
    M5.Lcd.fillRect(bx + threshX - 1, by, 2, bh, AMBER_DIM); // threshold marker
    if (fillW > 0) {
      if (fillW <= threshX) {
        M5.Lcd.fillRect(bx, by, fillW, bh, AMBER_HI);        // bright = dit zone
      } else {
        M5.Lcd.fillRect(bx, by, threshX, bh, AMBER_HI);      // bright up to threshold
        M5.Lcd.fillRect(bx + threshX, by, fillW - threshX, bh, AMBER_MED); // medium = dah zone
        M5.Lcd.fillRect(bx + threshX - 1, by, 2, bh, AMBER_DIM); // redraw marker on top
      }
    }
  }

  if (word_cw != prev_word_cw) {
    M5.Lcd.fillRect(0, yBase, 135, 40, BLACK);
    M5.Lcd.setTextColor(AMBER_HI);
    M5.Lcd.setTextFont(4);
    M5.Lcd.setCursor(3, yBase + 5);
    M5.Lcd.print(word_cw);
    prev_word_cw = word_cw;
  }

  if (millis() - pause_start >= (unsigned long)letter_pause_length && letter_pause_count == 0) {
    String morse_char = "";
    for (int i = 0; i < 50; i++) {
      if (word_cw == morsecode[i][0]) { morse_char = morsecode[i][1]; break; }
    }
    M5.Lcd.fillRect(0, yBase + 45, 135, 50, BLACK);
    M5.Lcd.setTextColor(AMBER_HI);
    M5.Lcd.setTextFont(4);
    M5.Lcd.drawCentreString(morse_char == "" ? "???" : morse_char, 67, yBase + 53, 4);
    M5.Lcd.fillRect(0, yBase, 135, 40, BLACK);
    word_cw = "";
    prev_word_cw = "";
    letter_pause_count = 1;
    return morse_char;
  }

  if (millis() - pause_start >= (unsigned long)word_pause_length && word_pause_count == 0) {
    word_pause_count = 1;
    return " ";
  }

  return "";
}






// Plays a Koch lesson character twice, reveals it, then waits. Opens menu on BtnB.
void runKochLesson(bool cumulative) {
  String ch = getLessonChar(settings[2], cumulative);
  if (playMorseCode(ch))        { openMenu(); return; }
  if (interruptibleDelay(500))  { openMenu(); return; }
  if (playMorseCode(ch))        { openMenu(); return; }
  if (interruptibleDelay(500))  { openMenu(); return; }
  M5.Lcd.fillRect(0, 30, 135, 150, BLACK);
  M5.Lcd.setTextColor(AMBER_HI);
  M5.Lcd.setTextFont(4);
  M5.Lcd.drawCentreString(ch, 67, 88, 4);
  M5.Lcd.setTextColor(AMBER_MED);
  M5.Lcd.setTextFont(2);
  M5.Lcd.drawCentreString(getMorsePattern(ch), 67, 118, 2);
  beepTone(BEEP_CORRECT_HZ);
  if (interruptibleDelay(1500)) { M5.Lcd.fillRect(0, 30, 135, 150, BLACK); openMenu(); return; }
  M5.Lcd.fillRect(0, 30, 135, 150, BLACK);
}


void drawATStats(int correct, int total) {
  if (total == 0) return;
  M5.Lcd.setTextFont(1);
  M5.Lcd.setTextColor(AMBER_DIM);
  M5.Lcd.drawRightString(String(correct) + "/" + String(total), 133, 152, 1);
}

void runAutoTrainer() {
  static int  at_lesson      = 2;
  static int  badness[42];           // +2 guard against GCC loop-optimizer false positive
  static int  overall        = 0;
  static int  session_correct = 0;
  static int  session_total   = 0;
  static bool initialized    = false;

  if (at_reset_pending || !initialized) {
    at_reset_pending = false;
    session_correct  = 0;
    session_total    = 0;
    for (int i = 0; i < KOCH_LESSON_COUNT; i++) badness[i] = 100;
    if (!loadAutoTrainer(&at_lesson, badness, &overall)) {
      at_lesson = 2;
      overall   = 0;
    }
    initialized = true;
    M5.Lcd.fillRect(0, 30, 135, 210, BLACK);
    drawAutoTrainerBars(badness, at_lesson, -1);
  }

  // Pick and play character
  int    idx = autoSelectChar(badness, at_lesson);
  String ch  = String(KOCH_CHARS[idx]);
  drawAutoTrainerBars(badness, at_lesson, idx);
  drawATStats(session_correct, session_total);
  if (playMorseCode(ch)) { openMenu(); return; }

  // Collect answer (up to 3 attempts, 10 s timeout per attempt)
  int  trials  = 0;
  bool correct = false;
  bool escaped = false;

  while (trials < 3 && !correct && !escaped) {
    String answer;
    unsigned long waitStart = millis();
    while (true) {
      M5.update();
      if (M5.BtnB.wasPressed())         { escaped = true; break; }
      if (millis() - waitStart > 10000) { trials = 3;     break; }
      answer = buttonKey(153);
      if (answer != "" && answer != " ") break;
    }
    if (escaped || trials == 3) break;

    if (answer == ch) {
      correct = true;
    } else {
      feedbackWrong();
      trials++;
      if (trials < 3) {
        if (interruptibleDelay(300)) { escaped = true; break; }
        if (playMorseCode(ch))       { escaped = true; break; }
      }
    }
  }

  if (escaped) { openMenu(); return; }

  session_total++;
  if (correct) {
    session_correct++;
    feedbackCorrect();
    if (badness[idx] > 5) badness[idx] = max(5, (int)(badness[idx] * 0.9));
    overall = max(0, (int)(overall * 0.875));

    // Auto-graduate: add next char when all active chars are learned
    if (at_lesson < KOCH_LESSON_COUNT && overall < 30) {
      bool all_learned = true;
      for (int i = 0; i < at_lesson; i++)
        if (badness[i] > 40) { all_learned = false; break; }
      if (all_learned) {
        at_lesson++;
        badness[at_lesson - 1] = 100;
        saveAutoTrainer(at_lesson, badness, overall);
        M5.Lcd.fillRect(0, 152, 135, 88, BLACK);
        M5.Lcd.setTextColor(AMBER_HI);
        M5.Lcd.setTextFont(2);
        M5.Lcd.drawCentreString("New letter!", 67, 155, 2);
        M5.Lcd.setTextFont(4);
        M5.Lcd.drawCentreString(String(KOCH_CHARS[at_lesson - 1]), 67, 175, 4);
        M5.Lcd.setTextColor(AMBER_MED);
        M5.Lcd.setTextFont(2);
        M5.Lcd.drawCentreString(getMorsePattern(String(KOCH_CHARS[at_lesson - 1])), 67, 208, 2);
        beepTone(BEEP_CORRECT_HZ); delay(120); beepTone(BEEP_CORRECT_HZ);
        if (interruptibleDelay(2200)) { openMenu(); return; }
        M5.Lcd.fillRect(0, 152, 135, 88, BLACK);
        drawAutoTrainerBars(badness, at_lesson, -1);
        drawATStats(session_correct, session_total);
        return;
      }
    }
    saveAutoTrainer(at_lesson, badness, overall);
  } else {
    // Wrong: reveal char, penalise
    M5.Lcd.fillRect(0, 152, 135, 88, BLACK);
    M5.Lcd.setTextColor(AMBER_MED);
    M5.Lcd.setTextFont(4);
    M5.Lcd.drawCentreString(ch, 67, 175, 4);
    M5.Lcd.setTextColor(AMBER_DIM);
    M5.Lcd.setTextFont(2);
    M5.Lcd.drawCentreString(getMorsePattern(ch), 67, 208, 2);
    badness[idx] = min(100, badness[idx] + 10);
    overall      = min(100, (int)(overall * 0.875 + 12));
    saveAutoTrainer(at_lesson, badness, overall);
    if (interruptibleDelay(1500)) { openMenu(); return; }
    M5.Lcd.fillRect(0, 152, 135, 88, BLACK);
  }

  drawAutoTrainerBars(badness, at_lesson, -1);
  drawATStats(session_correct, session_total);
  interruptibleDelay(300);
}


void screen_power() {
  if (millis() - pause_start >= SCREEN_TIMEOUT_MS) {
    M5.Axp.ScreenBreath(0);
    screen_on = false;
  }
}






void showSplash() {
  M5.Lcd.fillScreen(BLACK);
  M5.Lcd.setTextColor(AMBER_HI);

  M5.Lcd.setTextFont(4);
  M5.Lcd.drawCentreString("N0DEF", 67, 70, 4);
  M5.Lcd.drawCentreString("TRAINER", 67, 100, 4);

  M5.Lcd.setTextFont(2);
  M5.Lcd.drawCentreString(VERSION, 67, 145, 2);

  M5.Lcd.setTextFont(1);
  M5.Lcd.setTextColor(AMBER_MED);
  M5.Lcd.drawCentreString("-.  -----  -..  .  ..-.", 67, 180, 1);
  M5.Lcd.setTextColor(AMBER_HI);

  delay(SPLASH_DELAY_MS);
  M5.Lcd.fillScreen(BLACK);
}

void setup() {
  M5.begin();
  Serial.begin(9600); // Start serial communication at 9600 baud rate
  M5.Lcd.fillScreen(BLACK);
  M5.Lcd.setTextColor(AMBER_HI);
  M5.Lcd.setRotation(0);
  showSplash();
  randomSeed(analogRead(0)); // Seed the random number generator
  EEPROM.begin(512); // Initialize the EEPROM with a size of 512 bytes
  loadSettingsFromEEPROM(); // Load the settings array from the EEPROM
  if (settings[0] == 255){
      settings[0] = 15;
      settings[1] = 1; // beep on
      settings[2] = 1;
      settings[S_FARN] = 0;
      saveSettingsToEEPROM();
  }
  if (settings[S_FARN] >= settings[S_WPM] || settings[S_FARN] > 39)
    settings[S_FARN] = 0;
  beep = (settings[1] == 1);
  updateTiming();
  pause_start = millis();

  openMenu();
}

void loop() {
  M5.update();



  if (!screen_on) {
    if (M5.BtnA.wasPressed() || M5.BtnB.wasPressed()) {
      M5.Axp.ScreenBreath(12);
      screen_on = true;
      pause_start = millis();
    }
    return;
  }

  screen_power();

  if (M5.BtnB.wasPressed()) openMenu();

  switch (mode) {

    case 0: { // Keyer
      String ch = buttonKey();
      if (ch != "") {
        if (ch == "backspace") decoded_text.remove(decoded_text.length() - 1, 1);
        else                   decoded_text += ch;
        print_decoded_text(decoded_text);
      }
      break;
    }

    case 1: runKochLesson(true);  break; // All Lessons
    case 2: runKochLesson(false); break; // One Lesson

    case 3: { // Echo Trainer
      String ch = getLessonChar(settings[2], true);
      if (playMorseCode(ch))        { openMenu(); break; }
      if (interruptibleDelay(1000)) { openMenu(); break; }

      M5.Lcd.fillRect(0, 30, 135, 65, BLACK);
      M5.Lcd.drawLine(0, 95, 135, 95, AMBER_DARK);

      int  trials  = 0;
      bool correct = false;
      bool escaped = false;

      while (trials < 3 && !correct) {
        String answer;
        while (true) {
          M5.update();
          if (M5.BtnB.wasPressed()) { escaped = true; break; }
          answer = buttonKey(100);
          if (answer != "" && answer != " ") break;
        }
        if (escaped) break;

        if (ch == answer) {
          beepTone(BEEP_CORRECT_HZ);
          correct = true;
        } else {
          beepTone(BEEP_WRONG_HZ);
          trials++;
          if (trials < 3) {
            if (interruptibleDelay(1000)) { escaped = true; break; }
            if (playMorseCode(ch))        { escaped = true; break; }
            M5.Lcd.fillRect(0, 30, 135, 65, BLACK);
            M5.Lcd.setTextColor(AMBER_HI);
            M5.Lcd.setTextFont(4);
            M5.Lcd.drawCentreString(ch, 67, 35, 4);
            M5.Lcd.setTextColor(AMBER_MED);
            M5.Lcd.setTextFont(2);
            M5.Lcd.drawCentreString(getMorsePattern(ch), 67, 65, 2);
          }
        }
      }

      M5.Lcd.fillRect(0, 30, 135, 180, BLACK);
      if (escaped) { openMenu(); break; }

      if (!correct) {
        M5.Lcd.setTextColor(AMBER_MED);
        M5.Lcd.setTextFont(4);
        M5.Lcd.drawCentreString(ch, 67, 35, 4);
        M5.Lcd.setTextColor(AMBER_DIM);
        M5.Lcd.setTextFont(2);
        M5.Lcd.drawCentreString(getMorsePattern(ch), 67, 65, 2);
        if (!interruptibleDelay(1000)) {
          if (playMorseCode(ch)) { openMenu(); break; }
        }
      }

      interruptibleDelay(1500);
      break;
    }

    case 4: runAutoTrainer(); break; // Auto Trainer
  }

  delay(5);
}
