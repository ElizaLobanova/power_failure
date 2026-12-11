/*
 * electronic-project.ino
 * Исследование влияния коротких просадок напряжения на тестовую программу.
 * Командный проект: пять функций-заглушек для параллельной реализации.
 *
 * ВАЖНО: проект не содержит реальных ключей, секретов и управления
 * ответственными внешними устройствами. Все испытания проводятся
 * в безопасном диапазоне на макетной плате.
 */

#include <Arduino.h>
#include <avr/wdt.h>

// -----------------------------------------------------------------------------
// Глобальные переменные для сбора статистики (заполняются функциями команды)
// -----------------------------------------------------------------------------

// Причина последнего сброса сохраняется до setup() для классификации.
// .noinit не позволяет C runtime обнулить значение до setup().
uint8_t g_lastResetCause __attribute__((section(".noinit")));

// Ранний этап запуска AVR: сохранить MCUSR и отключить оставшийся WDT.
void captureResetCauseAndDisableWatchdog(void)
  __attribute__((naked, section(".init3")));

void captureResetCauseAndDisableWatchdog(void) {
  g_lastResetCause = MCUSR;
  MCUSR = 0;
  wdt_disable();
}

// Счётчики для обязательного результата: доля ошибок / перезагрузок
volatile unsigned long g_totalExecutions = 0;   // всего циклов исполнения
volatile unsigned long g_errorExecutions = 0;   // циклов с ошибкой исполнения
volatile unsigned long g_rebootCount = 0;       // зафиксированных перезагрузок

// Флаг, сигнализирующий, что состояние после сбоя восстановлено корректно
bool g_stateRecovered = false;
// ============================================================
// SOFTWARE PROTECTION — DIANA
// ============================================================

// Коды событий программной защиты
enum SoftwareEventCode : uint8_t {
  SW_EVENT_STARTUP = 1,
  SW_EVENT_WATCHDOG_ENABLED = 2,
  SW_EVENT_SAFE_MODE = 3,
  SW_EVENT_ERROR = 4
};

// Структура записи журнала
struct SoftwareLogEntry {
  unsigned long timestampMs;
  uint8_t eventCode;
};

// Кольцевой журнал событий в RAM
static const uint8_t SW_LOG_CAPACITY = 8;

SoftwareLogEntry g_softwareLog[SW_LOG_CAPACITY];

uint8_t g_softwareLogIndex = 0;
uint8_t g_softwareLogCount = 0;

// Флаг безопасного режима
bool g_softwareSafeMode = false;

// Код классификации ошибки, полученный от члена команды №3
uint8_t g_lastErrorType = 0;

// -----------------------------------------------------------------------------
// Прототипы пяти функций (каждая реализуется отдельным членом команды)
// -----------------------------------------------------------------------------

void initHardwareProtection();                         // Член 1: аппаратные методы
void initSoftwareProtection();                         // Член 2: программные методы
uint8_t classifyPowerFailureError(uint8_t resetCause); // Член 3: типы ошибок
void executePowerFailureTest(unsigned long testDurationMs); // Член 4: тестирование
bool recoverAndValidateState();                        // Член 5: восстановление

// Вспомогательные функции Дианы
void softwareProtectionLogEvent(uint8_t eventCode);
void softwareProtectionFeedWatchdog();
void enterSoftwareSafeMode();


// -----------------------------------------------------------------------------
// setup() — выполняется один раз после включения или сброса
// -----------------------------------------------------------------------------
void setup() {
  Serial.begin(115200);
  while (!Serial) { ; } // ожидание последовательного порта (для отладочных плат)

  Serial.println(F("=== electronic-project: power-failure test ==="));

  // 1. Аппаратная защита (член команды №1)
  initHardwareProtection();

  // 2. Программная защита (член команды №2)
  initSoftwareProtection();


  // 3. Диагностика и передача сохранённой причины сброса классификатору.
  //    MCUSR сохранён на раннем этапе запуска AVR в секции .init3,
  //    до очистки флагов и отключения оставшегося Watchdog.
  Serial.print(F("[RESET] Saved MCUSR flags: 0x"));
  Serial.println(g_lastResetCause, HEX);

  // Предварительная проверка флага WDT для диагностики.
  // Полную классификацию причин выполняет функция участника №3.
  if (g_lastResetCause & _BV(WDRF)) {
    Serial.println(F("[RESET] Watchdog reset flag detected"));
  } else {
    Serial.println(F("[RESET] Watchdog reset flag not detected"));
  }

  // Передаём исходные флаги MCUSR классификатору участника №3.
  g_lastErrorType = classifyPowerFailureError(g_lastResetCause);

  // 4. Если причина сброса — просадка питания или watchdog,
  //    пытаемся восстановить состояние (член команды №5)
  if (g_lastResetCause != 0) {
    g_stateRecovered = recoverAndValidateState();
    if (g_stateRecovered) {
      g_rebootCount++;
      Serial.println(F("State recovered after reset."));
    } else {
      Serial.println(F("State recovery FAILED. Safe mode."));
      enterSoftwareSafeMode();
    }
  }

  Serial.print(F("Error type code: "));
  Serial.println(g_lastErrorType);
}

// -----------------------------------------------------------------------------
// loop() — основной цикл; здесь запускается тест (член команды №4)
// -----------------------------------------------------------------------------
void loop() {
  // Обслуживание Watchdog в основном цикле.
  softwareProtectionFeedWatchdog();

  // В безопасном режиме обычные испытания не запускаются.
  if (g_softwareSafeMode) {
    delay(100);
    softwareProtectionFeedWatchdog();
    return;
  }

  // Если тест участника №4 станет длительным/блокирующим,
  // внутри его циклов также потребуется обслуживать Watchdog.
  if (g_totalExecutions == 0) {
    executePowerFailureTest(10000);
  }

  // Подсчёт «обычных» исполнений (для статистики)
  g_totalExecutions++;
  delay(100);

  softwareProtectionFeedWatchdog();
}

// -----------------------------------------------------------------------------
// 1: Аппаратные методы защиты
// Ответственный: Anastasia
// -----------------------------------------------------------------------------
void initHardwareProtection() {
  Serial.println(F("[HW] initHardwareProtection: start"));

  // 1. Диагностика причины сброса.
  //    g_lastResetCause уже сохранён в .init3 до обнуления MCUSR.
  if (g_lastResetCause & _BV(BORF)) {
    Serial.println(F("[HW] BORF set: brown-out reset detected"));
  } else {
    Serial.println(F("[HW] BORF not set"));
  }

  // 2. BOD (Brown-Out Detector).
  //    На ATmega328P порог BOD (BODLEVEL) задаётся ФЬЮЗАМИ, а не кодом.
  //    В рантайме нельзя поменять порог BOD. Нужно выставить фьюзы
  //    в программаторе, например BODLEVEL для 2.7 В или 4.3 В
  //    по datasheet ATmega328P и требованиям платы.
  //
  //    MCUCR/BODS/BODSE управляют только поведением BOD во sleep-режимах,
  //    а не порогом срабатывания. Поэтому здесь ничего принудительно
  //    не включаем, чтобы не сломать ожидаемое поведение платы.
  Serial.println(F("[HW] BOD threshold must be configured by fuses"));

  // 3. Подготовка ADC для контроля напряжения питания через внутренний
  //    опорный источник 1.1 В (bandgap). Это позволяет позже вычислять Vcc:
  //    Vcc_mV = 1100 * 1024 / ADC.
  //
  //    ADMUX: REFS0 = 1 (AVcc как опора), MUX[3:0] = 1110 (канал 14, bandgap).
  ADMUX = _BV(REFS0) | _BV(MUX3) | _BV(MUX2) | _BV(MUX1);

  //    ADEN = 1, prescaler = 128 (ADPS2:0 = 111).
  ADCSRA = _BV(ADEN) | _BV(ADPS2) | _BV(ADPS1) | _BV(ADPS0);

  //    Первое преобразование после включения ADC — холостое.
  ADCSRA |= _BV(ADSC);
  while (ADCSRA & _BV(ADSC)) {
    // ожидание завершения преобразования
  }
  (void)ADC; // сброс результата первого преобразования

  Serial.println(F("[HW] ADC Vcc monitor initialized (bandgap channel)"));

  // 4. Примечание по внешнему делителю.
  //    Если на плате есть внешний делитель для раннего обнаружения просадки,
  //    его сигнал можно подать, например, на A0 и читать через analogRead(A0).
  //    В этой функции конкретный пин не настраиваем, чтобы не конфликтовать
  //    с другими членами команды. При необходимости добавьте:
  //
  //      pinMode(A0, INPUT);
  //
  //    и отдельную функцию мониторинга, которая при опасном напряжении
  //    отключает необязательную периферию и переводит систему в safe mode.

  // 5. Не отключаем Serial/SPI/TWI и не трогаем WDT:
  //    Serial нужен для диагностики, WDT настраивается в
  //    initSoftwareProtection(). Отключение периферии при просадке
  //    должно выполняться в обработчике мониторинга питания,
  //    а не на этапе инициализации.

  Serial.println(F("[HW] initHardwareProtection: done"));
}
// -----------------------------------------------------------------------------
// 2: Программные методы защиты
// -----------------------------------------------------------------------------
void initSoftwareProtection() {
  Serial.println(F("[SW] Initializing software protection"));

  // Подготовка безопасного режима
  g_softwareSafeMode = false;

  // Инициализация журнала событий в RAM
  g_softwareLogIndex = 0;
  g_softwareLogCount = 0;
  softwareProtectionLogEvent(SW_EVENT_STARTUP);
  Serial.println(F("[SW] Event log initialized"));

  // Предыдущий WDT отключён на раннем этапе запуска (.init3).
  // Включаем сторожевой таймер ATmega328P на 8 секунд.
  wdt_enable(WDTO_8S);
  softwareProtectionLogEvent(SW_EVENT_WATCHDOG_ENABLED);
  Serial.println(F("[SW] Watchdog enabled: 8 seconds"));

  Serial.println(F("[SW] Software protection initialized"));
}
// ============================================================
// SOFTWARE PROTECTION — DIANA
// Журнал программных событий
// ============================================================

void softwareProtectionLogEvent(uint8_t eventCode) {

  g_softwareLog[g_softwareLogIndex].timestampMs = millis();

  g_softwareLog[g_softwareLogIndex].eventCode = eventCode;

  g_softwareLogIndex++;

  if (g_softwareLogIndex >= SW_LOG_CAPACITY) {
    g_softwareLogIndex = 0;
  }

  if (g_softwareLogCount < SW_LOG_CAPACITY) {
    g_softwareLogCount++;
  }
}
// Обслуживание сторожевого таймера
void softwareProtectionFeedWatchdog() {
  wdt_reset();
}

// Переход программной защиты в безопасный режим
void enterSoftwareSafeMode() {

  g_softwareSafeMode = true;

  softwareProtectionLogEvent(SW_EVENT_SAFE_MODE);

  Serial.println(F("[SW] SAFE MODE ACTIVATED"));
}



// -----------------------------------------------------------------------------
// 3: Типы ошибок при сбоях питания
// -----------------------------------------------------------------------------
// Ответственный: Завертан Аристарх
// -----------------------------------------------------------------------------

#include <avr/io.h>

uint8_t classifyPowerFailureError(uint8_t resetCause) {
  // BORF — сброс при снижении напряжения питания.
  // При нескольких флагах этому признаку отдаётся приоритет.
  if (resetCause & (1U << BORF)) {
    return 1;
  }

  // WDRF — сброс сторожевым таймером.
  // Сам по себе не доказывает зависание из-за питания.
  if (resetCause & (1U << WDRF)) {
    return 2;
  }

  // Неизвестная или другая причина сброса.
  return 0;
}

// -----------------------------------------------------------------------------
// 4: Методы тестирования сбоев питания
// Ответственный: Ксения
// -----------------------------------------------------------------------------

// Вспомогательные прототипы (определения — ниже, в секции №5)
static bool savePersistentState();
static uint16_t readVccMv();

// Измерение напряжения питания Vcc через bandgap-источник 1.1 В.
// Возвращает Vcc в мВ или 0 при ошибке измерения.
static uint16_t readVccMv() {
  // REFS0 = 1 (AVcc как опора), MUX[3:0] = 1110 (канал 14, bandgap).
  ADMUX = _BV(REFS0) | _BV(MUX3) | _BV(MUX2) | _BV(MUX1);
  delayMicroseconds(200);        // стабилизация мультиплексора
  ADCSRA |= _BV(ADSC);           // старт преобразования
  while (ADCSRA & _BV(ADSC)) { } // ожидание
  uint16_t adc = ADC;
  if (adc == 0) return 0;
  // Vcc_mV = 1100 * 1024 / ADC
  return (uint16_t)((1100UL * 1024UL) / adc);
}

void executePowerFailureTest(unsigned long testDurationMs) {
  Serial.print(F("[TEST] executePowerFailureTest: start, duration = "));
  Serial.print(testDurationMs);
  Serial.println(F(" ms"));

  // --- Параметры теста ---
  const unsigned long ITERATION_DELAY_MS    = 10;   // мс между итерациями
  const unsigned long SAVE_INTERVAL_MS      = 2000; // период сохранения в EEPROM
  const uint16_t      VCC_DIP_THRESHOLD_MV  = 3300; // порог реальной просадки
  const uint8_t       SIMULATED_DIP_PERCENT = 2;    // % имитированных просадок

  // --- Локальные счётчики ---
  uint32_t localTotal  = 0;
  uint32_t localErrors = 0;
  uint32_t localDips   = 0;

  const unsigned long startMs    = millis();
  unsigned long       lastSaveMs = startMs;

  // LCG для воспроизводимой имитации «случайных» просадок.
  // На реальном стенде этот блок нужно заменить аппаратной имитацией
  // (MOSFET-ключ и т.п.). Сейчас он даёт ненулевую статистику ошибок
  // на здоровом питании — полезно для проверки логики подсчёта.
  uint32_t lcgState = 0x12345678UL;

  while (millis() - startMs < testDurationMs) {
    // 1. Обслужить сторожевой таймер (тест длительный).
    softwareProtectionFeedWatchdog();

    // 2. Измерить Vcc. На здоровом питании ~5000 мВ.
    uint16_t vcc_mv = readVccMv();

    // 3. «Единица работы»: короткий счётчик, чтобы цикл не оптимизировался.
    volatile uint32_t work = 0;
    for (uint16_t i = 0; i < 64; ++i) work += i;
    (void)work;

    // 4. Учесть попытку исполнения.
    ++localTotal;
    ++g_totalExecutions;

    // 5. Классифицировать событие.
    bool errorDetected = false;

    // 5a. Реальная просадка: Vcc ниже порога.
    if (vcc_mv != 0 && vcc_mv < VCC_DIP_THRESHOLD_MV) {
      ++localDips;
      errorDetected = true;
    }

    // 5b. Безопасная программная имитация просадки.
    lcgState = lcgState * 1664525UL + 1013904223UL;
    uint8_t rnd = (uint8_t)((lcgState >> 16) & 0xFF);
    if ((rnd % 100) < SIMULATED_DIP_PERCENT) {
      ++localDips;
      errorDetected = true;
    }

    if (errorDetected) {
      ++localErrors;
      ++g_errorExecutions;
    }

    // 6. Периодически сохранять состояние в EEPROM,
    //    чтобы восстановление после сброса увидело актуальные счётчики.
    if (millis() - lastSaveMs >= SAVE_INTERVAL_MS) {
      savePersistentState();
      lastSaveMs = millis();
    }

    // 7. Пауза между итерациями (WDT уже обслужен в начале итерации).
    delay(ITERATION_DELAY_MS);
  }

  // Финальное сохранение — чтобы статистика была консистентной
  // даже при сбросе сразу после теста.
  savePersistentState();

  // --- Печать результатов ---
  Serial.print(F("[TEST] iterations = "));
  Serial.print(localTotal);
  Serial.print(F(", errors = "));
  Serial.print(localErrors);
  Serial.print(F(", dips detected = "));
  Serial.println(localDips);

  // Доля ошибок в % с двумя знаками (целочисленно, без float).
  if (localTotal > 0) {
    unsigned long pctX100 = (unsigned long)localErrors * 10000UL / localTotal;
    Serial.print(F("[TEST] error rate = "));
    Serial.print(pctX100 / 100);
    Serial.print('.');
    if ((pctX100 % 100) < 10) Serial.print('0');
    Serial.print(pctX100 % 100);
    Serial.println(F(" %"));
  } else {
    Serial.println(F("[TEST] error rate = n/a (no iterations)"));
  }

  Serial.println(F("[TEST] executePowerFailureTest: done"));
}
// -----------------------------------------------------------------------------
// 5: Восстановление и повторная проверка состояния
// -----------------------------------------------------------------------------
#include <EEPROM.h>
#include <stddef.h>
#include <string.h>

// --- Формат энергонезависимого образа состояния ---
// Магия и версия позволяют отличить «свой» образ от мусора в EEPROM
// после короткой просадки питания.
static const uint32_t STATE_MAGIC   = 0x50465453UL; // 'P','F','T','S'
static const uint16_t STATE_VERSION = 0x0001;
static const int      STATE_ADDR    = 0;            // смещение в EEPROM

// Структура, которая атомарно хранится в EEPROM.
// crc считается по всем предшествующим полям.
struct PersistentState {
  uint32_t magic;
  uint16_t version;
  uint16_t lastErrorType;
  uint32_t totalExecutions;
  uint32_t errorExecutions;
  uint32_t rebootCount;
  uint32_t crc;
};

// --- Компактный CRC32 (IEEE 802.3), без внешних зависимостей ---
static uint32_t crc32_begin() { return 0xFFFFFFFFUL; }

static uint32_t crc32_update(uint32_t crc, const void *data, size_t len) {
  const uint8_t *p = (const uint8_t *)data;
  for (size_t i = 0; i < len; ++i) {
    crc ^= p[i];
    for (uint8_t b = 0; b < 8; ++b) {
      uint32_t mask = (uint32_t)-(int32_t)(crc & 1UL);
      crc = (crc >> 1) ^ (0xEDB88320UL & mask);
    }
  }
  return crc;
}

// Явный прототип функции, чтобы Arduino IDE не вставляла его перед структурой
static uint32_t computeStateCrc(const PersistentState &s);

static uint32_t crc32_final(uint32_t crc) { return crc ^ 0xFFFFFFFFUL; }

// CRC по всем полям структуры, предшествующим crc
static uint32_t computeStateCrc(const PersistentState &s) {
  return crc32_final(
      crc32_update(crc32_begin(), &s, offsetof(PersistentState, crc)));
}

// Вспомогательная функция сохранения (может использоваться другими членами
// команды, например, из executePowerFailureTest() по завершении теста).
static bool savePersistentState() {
  PersistentState s;
  memset(&s, 0, sizeof(s));            // обнуляем padding, чтобы memcmp был корректен
  s.magic           = STATE_MAGIC;
  s.version         = STATE_VERSION;
  s.lastErrorType   = g_lastErrorType;
  s.totalExecutions = (uint32_t)g_totalExecutions;
  s.errorExecutions = (uint32_t)g_errorExecutions;
  s.rebootCount     = (uint32_t)g_rebootCount;
  s.crc             = computeStateCrc(s);

  // Пишем только при отличии — экономим ресурс EEPROM
  PersistentState cur;
  EEPROM.get(STATE_ADDR, cur);
  if (memcmp(&cur, &s, sizeof(s)) == 0) {
    return true;
  }
  EEPROM.put(STATE_ADDR, s);
  return true;
}

// --- Обнуление статистики в «безопасное» состояние ---
static void resetStatsToDefaults() {
  g_totalExecutions = 0;
  g_errorExecutions = 0;
  g_rebootCount     = 0;
  g_lastErrorType   = 0;
  g_stateRecovered  = false;
}

// --- Основная функция ---
bool recoverAndValidateState() {
  // Ответственный: Элиза
  Serial.println(F("[RECOVER] recoverAndValidateState: start"));

  // 1. Прочитать образ состояния из EEPROM
  PersistentState s;
  EEPROM.get(STATE_ADDR, s);

  // 2. Проверить сигнатуру
  if (s.magic != STATE_MAGIC) {
    Serial.println(F("[RECOVER] bad magic — cold start, reset to defaults"));
    resetStatsToDefaults();
    // Не оставляем мусор: пишем чистый образ, чтобы следующие save работали
    savePersistentState();
    return false;
  }

  // 3. Проверить версию формата
  if (s.version != STATE_VERSION) {
    Serial.print(F("[RECOVER] version mismatch: "));
    Serial.println(s.version);
    resetStatsToDefaults();
    savePersistentState();
    return false;
  }

  // 4. Проверить целостность по CRC
  uint32_t crc_calc = computeStateCrc(s);
  if (crc_calc != s.crc) {
    Serial.print(F("[RECOVER] CRC mismatch: stored=0x"));
    Serial.print(s.crc, HEX);
    Serial.print(F(", calc=0x"));
    Serial.println(crc_calc, HEX);
    resetStatsToDefaults();
    // Повреждённый образ не оставляем — иначе будем «восстанавливаться» из мусора
    memset(&s, 0, sizeof(s));
    EEPROM.put(STATE_ADDR, s);
    return false;
  }

  // 5. Восстановить глобальные переменные
  g_totalExecutions = s.totalExecutions;
  g_errorExecutions = s.errorExecutions;
  g_rebootCount     = s.rebootCount;
  g_lastErrorType   = s.lastErrorType;

  Serial.print(F("[RECOVER] restored: total="));
  Serial.print(g_totalExecutions);
  Serial.print(F(", errors="));
  Serial.print(g_errorExecutions);
  Serial.print(F(", reboots="));
  Serial.print(g_rebootCount);
  Serial.print(F(", errType="));
  Serial.println(g_lastErrorType);

  // 6. Повторная инициализация периферии.
  //    В текущей архитектуре Serial и защита уже подняты в setup(),
  //    но здесь уместно «перевзвести» watchdog и переинициализировать
  //    критичные подсистемы, которые могли сбиться при просадке:
  //
  //      wdt_reset();                          // если WDT включён
  //      // initHardwareProtection();          // при необходимости
  //      // initSoftwareProtection();          // при необходимости
  //
  //    ВАЖНО: не вызываем Serial.begin() повторно, чтобы не потерять
  //    диагностический вывод текущей сессии.

  // 7. Пометить успешное восстановление.
  //    g_rebootCount++ делает setup() — здесь НЕ дублируем.
  g_stateRecovered = true;

  Serial.println(F("[RECOVER] recoverAndValidateState: OK"));
  return true;
}
