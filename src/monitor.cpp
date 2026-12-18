#include <Arduino.h>
#include <WiFi.h>
#include "mbedtls/md.h"
#include "HTTPClient.h"
#include <NTPClient.h>
#include <WiFiUdp.h>
#include <list>
#include <cstring>
#include <cstdlib>
#include "mining.h"
#include "utils.h"
#include "monitor.h"
#include "drivers/storage/storage.h"
#include "drivers/devices/device.h"

extern uint32_t templates;
extern uint32_t hashes;
extern uint32_t Mhashes;
extern uint32_t totalKHashes;
extern uint32_t elapsedKHs;
extern uint64_t upTime;

extern uint32_t shares; // increase if blockhash has 32 bits of zeroes
extern uint32_t valids; // increased if blockhash <= targethalfshares

extern double best_diff; // track best diff

extern monitor_data mMonitor;

//from saved config
extern TSettings Settings; 
bool invertColors = false;

WiFiUDP ntpUDP;
NTPClient timeClient(ntpUDP, "europe.pool.ntp.org", 3600, 60000);
unsigned int bitcoin_price=0;
String current_block = "793261";
global_data gData;
pool_data pData;
String poolAPIUrl;


void setup_monitor(void){
    /******** TIME ZONE SETTING *****/

    timeClient.begin();
    
    // Adjust offset depending on your zone
    // GMT +2 in seconds (zona horaria de Europa Central)
    timeClient.setTimeOffset(3600 * Settings.Timezone);

    Serial.println("TimeClient setup done");
    // Resolve the selected pool on every board; some displays use these stats.
    poolAPIUrl = getPoolAPIUrl();
    Serial.println("poolAPIUrl: " + poolAPIUrl);
}

unsigned long mGlobalUpdate =0;

void updateGlobalData(void){
    
    if((mGlobalUpdate == 0) || (millis() - mGlobalUpdate > UPDATE_Global_min * 60 * 1000)){
    
        if (WiFi.status() != WL_CONNECTED) return;
            
        //Make first API call to get global hash and current difficulty
        HTTPClient http;
        http.setTimeout(10000);
        try {
        http.begin(getGlobalHash);
        int httpCode = http.GET();

        if (httpCode == HTTP_CODE_OK) {
            String payload = http.getString();
            
            StaticJsonDocument<1024> doc;
            deserializeJson(doc, payload);
            String temp = "";
            if (doc.containsKey("currentHashrate")) temp = String(doc["currentHashrate"].as<float>());
            if(temp.length()>18 + 3) //Exahashes more than 18 digits + 3 digits decimals
              gData.globalHash = temp.substring(0,temp.length()-18 - 3);
            if (doc.containsKey("currentDifficulty")) temp = String(doc["currentDifficulty"].as<float>());
            if(temp.length()>10 + 3){ //Terahash more than 10 digits + 3 digit decimals
              temp = temp.substring(0,temp.length()-10 - 3);
              gData.difficulty = temp.substring(0,temp.length()-2) + "." + temp.substring(temp.length()-2,temp.length()) + "T";
            }
            doc.clear();

            mGlobalUpdate = millis();
        }
        http.end();

      
        //Make third API call to get fees
        http.begin(getFees);
        httpCode = http.GET();

        if (httpCode == HTTP_CODE_OK) {
            String payload = http.getString();
            
            StaticJsonDocument<1024> doc;
            deserializeJson(doc, payload);
            String temp = "";
            if (doc.containsKey("halfHourFee")) gData.halfHourFee = doc["halfHourFee"].as<int>();
#ifdef SCREEN_FEES_ENABLE
            if (doc.containsKey("fastestFee"))  gData.fastestFee = doc["fastestFee"].as<int>();
            if (doc.containsKey("hourFee"))     gData.hourFee = doc["hourFee"].as<int>();
            if (doc.containsKey("economyFee"))  gData.economyFee = doc["economyFee"].as<int>();
            if (doc.containsKey("minimumFee"))  gData.minimumFee = doc["minimumFee"].as<int>();
#endif
            doc.clear();

            mGlobalUpdate = millis();
        }
        
        http.end();
        } catch(...) {
          Serial.println("Global data HTTP error caught");
          http.end();
        }
    }
}

unsigned long mHeightUpdate = 0;

String getBlockHeight(void){
    
    if((mHeightUpdate == 0) || (millis() - mHeightUpdate > UPDATE_Height_min * 60 * 1000)){
    
        if (WiFi.status() != WL_CONNECTED) return current_block;
            
        HTTPClient http;
        http.setTimeout(10000);
        try {
        http.begin(getHeightAPI);
        int httpCode = http.GET();

        if (httpCode == HTTP_CODE_OK) {
            String payload = http.getString();
            payload.trim();

            current_block = payload;

            mHeightUpdate = millis();
        }        
        http.end();
        } catch(...) {
          Serial.println("Height HTTP error caught");
          http.end();
        }
    }
  
  return current_block;
}

unsigned long mBTCUpdate = 0;

String getBTCprice(void){
    
    if((mBTCUpdate == 0) || (millis() - mBTCUpdate > UPDATE_BTC_min * 60 * 1000)){
    
        if (WiFi.status() != WL_CONNECTED) {
            static char price_buffer[16];
            snprintf(price_buffer, sizeof(price_buffer), "$%u", bitcoin_price);
            return String(price_buffer);
        }
        
        HTTPClient http;
        http.setTimeout(10000);
        bool priceUpdated = false;

        try {
        http.begin(getBTCAPI);
        int httpCode = http.GET();

        if (httpCode == HTTP_CODE_OK) {
            String payload = http.getString();

            StaticJsonDocument<1024> doc;
            deserializeJson(doc, payload);
          
            if (doc.containsKey("bitcoin") && doc["bitcoin"].containsKey("usd")) {
                bitcoin_price = doc["bitcoin"]["usd"];
            }

            doc.clear();

            mBTCUpdate = millis();
        }
        
        http.end();
        } catch(...) {
          Serial.println("BTC price HTTP error caught");
          http.end();
        }
    }  
  
  static char price_buffer[16];
  snprintf(price_buffer, sizeof(price_buffer), "$%u", bitcoin_price);
  return String(price_buffer);
}

unsigned long mTriggerUpdate = 0;
unsigned long initialMillis = millis();
unsigned long initialTime = 0;
unsigned long mPoolUpdate = 0;

void getTime(unsigned long* currentHours, unsigned long* currentMinutes, unsigned long* currentSeconds){
  
  //Check if need an NTP call to check current time
  if((mTriggerUpdate == 0) || (millis() - mTriggerUpdate > UPDATE_PERIOD_h * 60 * 60 * 1000)){ //60 sec. * 60 min * 1000ms
    if(WiFi.status() == WL_CONNECTED) {
        if(timeClient.update()) mTriggerUpdate = millis(); //NTP call to get current time
        initialTime = timeClient.getEpochTime(); // Guarda la hora inicial (en segundos desde 1970)
        Serial.print("TimeClient NTPupdateTime ");
    }
  }

  unsigned long elapsedTime = (millis() - mTriggerUpdate) / 1000; // Tiempo transcurrido en segundos
  unsigned long currentTime = initialTime + elapsedTime; // La hora actual

  // convierte la hora actual en horas, minutos y segundos
  *currentHours = currentTime % 86400 / 3600;
  *currentMinutes = currentTime % 3600 / 60;
  *currentSeconds = currentTime % 60;
}

String getDate(){
  
  unsigned long elapsedTime = (millis() - mTriggerUpdate) / 1000; // Tiempo transcurrido en segundos
  unsigned long currentTime = initialTime + elapsedTime; // La hora actual

  // Convierte la hora actual (epoch time) en una estructura tm
  struct tm *tm = localtime((time_t *)&currentTime);

  int year = tm->tm_year + 1900; // tm_year es el número de años desde 1900
  int month = tm->tm_mon + 1;    // tm_mon es el mes del año desde 0 (enero) hasta 11 (diciembre)
  int day = tm->tm_mday;         // tm_mday es el día del mes

  char currentDate[20];
  sprintf(currentDate, "%02d/%02d/%04d", tm->tm_mday, tm->tm_mon + 1, tm->tm_year + 1900);

  return String(currentDate);
}

String getTime(void){
  unsigned long currentHours, currentMinutes, currentSeconds;
  getTime(&currentHours, &currentMinutes, &currentSeconds);

  char LocalHour[10];
  sprintf(LocalHour, "%02d:%02d", currentHours, currentMinutes);
  
  String mystring(LocalHour);
  return LocalHour;
}

enum EHashRateScale
{
  HashRateScale_99KH,
  HashRateScale_999KH,
  HashRateScale_9MH
};

static EHashRateScale s_hashrate_scale = HashRateScale_99KH;
static uint32_t s_skip_first = 3;
static double s_top_hashrate = 0.0;

static std::list<double> s_hashrate_avg_list;
static double s_hashrate_summ = 0.0;
static uint8_t s_hashrate_recalc = 0;

String getCurrentHashRate(unsigned long mElapsed)
{
  double hashrate = (double)elapsedKHs * 1000.0 / (double)mElapsed;

  s_hashrate_summ += hashrate;
  s_hashrate_avg_list.push_back(hashrate);
  if (s_hashrate_avg_list.size() > 10)
  {
    s_hashrate_summ -= s_hashrate_avg_list.front();
    s_hashrate_avg_list.pop_front();
  }

  ++s_hashrate_recalc;
  if (s_hashrate_recalc == 0)
  {
    s_hashrate_summ = 0.0;
    for (auto itt = s_hashrate_avg_list.begin(); itt != s_hashrate_avg_list.end(); ++itt)
      s_hashrate_summ += *itt;
  }

  double avg_hashrate = s_hashrate_summ / (double)s_hashrate_avg_list.size();
  if (avg_hashrate < 0.0)
    avg_hashrate = 0.0;

  if (s_skip_first > 0)
  {
    s_skip_first--;
  } else
  {
    if (avg_hashrate > s_top_hashrate)
    {
      s_top_hashrate = avg_hashrate;
      if (avg_hashrate > 999.9)
        s_hashrate_scale = HashRateScale_9MH;
      else if (avg_hashrate > 99.9)
        s_hashrate_scale = HashRateScale_999KH;
    }
  }

  switch (s_hashrate_scale)
  {
    case HashRateScale_99KH:
      return String(avg_hashrate, 2);
    case HashRateScale_999KH:
      return String(avg_hashrate, 1);
    default:
      return String((int)avg_hashrate );
  }
}

mining_data getMiningData(unsigned long mElapsed)
{
  mining_data data;

  char best_diff_string[16] = {0};
  suffix_string(best_diff, best_diff_string, 16, 0);

  char timeMining[15] = {0};
  uint64_t tm = upTime;
  int secs = tm % 60;
  tm /= 60;
  int mins = tm % 60;
  tm /= 60;
  int hours = tm % 24;
  int days = tm / 24;
  sprintf(timeMining, "%01d  %02d:%02d:%02d", days, hours, mins, secs);

  data.completedShares = shares;
  data.totalMHashes = Mhashes;
  data.totalKHashes = totalKHashes;
  data.currentHashRate = getCurrentHashRate(mElapsed);
  data.templates = templates;
  data.bestDiff = best_diff_string;
  data.timeMining = timeMining;
  data.valids = valids;
  data.temp = String(temperatureRead(), 0);
  data.currentTime = getTime();

  return data;
}

clock_data getClockData(unsigned long mElapsed)
{
  clock_data data;

  data.completedShares = shares;
  data.totalKHashes = totalKHashes;
  data.currentHashRate = getCurrentHashRate(mElapsed);
  data.btcPrice = getBTCprice();
  data.blockHeight = getBlockHeight();
  data.currentTime = getTime();
  data.currentDate = getDate();

  return data;
}

clock_data_t getClockData_t(unsigned long mElapsed)
{
  clock_data_t data;

  data.valids = valids;
  data.currentHashRate = getCurrentHashRate(mElapsed);
  getTime(&data.currentHours, &data.currentMinutes, &data.currentSeconds);

  return data;
}

coin_data getCoinData(unsigned long mElapsed)
{
  coin_data data;

  updateGlobalData(); // Update gData vars asking mempool APIs

  data.completedShares = shares;
  data.totalKHashes = totalKHashes;
  data.currentHashRate = getCurrentHashRate(mElapsed);
  data.btcPrice = getBTCprice();
  data.currentTime = getTime();
#ifdef SCREEN_FEES_ENABLE
  data.hourFee = String(gData.hourFee);
  data.fastestFee = String(gData.fastestFee);
  data.economyFee = String(gData.economyFee);
  data.minimumFee = String(gData.minimumFee);
#endif
  data.halfHourFee = String(gData.halfHourFee) + " sat/vB";
  data.netwrokDifficulty = gData.difficulty;
  data.globalHashRate = gData.globalHash;
  data.blockHeight = getBlockHeight();

  unsigned long currentBlock = data.blockHeight.toInt();
  unsigned long remainingBlocks = (((currentBlock / HALVING_BLOCKS) + 1) * HALVING_BLOCKS) - currentBlock;
  data.progressPercent = (HALVING_BLOCKS - remainingBlocks) * 100 / HALVING_BLOCKS;
  data.remainingBlocks = String(remainingBlocks) + " BLOCKS";

  return data;
}

String getPoolAPIUrl(void) {
    const String address = Settings.PoolAddress;

    if (address == "public-pool.io")
        return String(getPublicPool);
    if (address == "pool.nerdminers.org")
        return "https://pool.nerdminers.org/users/";
    if (address == "solo.ckpool.org")
        return String(getCkpool);
    if (address == "pool.sethforprivacy.com" || address == "pool.solomining.de")
        return "https://" + address + "/api/client/";
    if (Settings.PoolPort == 2018)
        // Local instance of public-pool.io on Umbrel or Start9
        return "http://" + address + ":2019/api/client/";

    // Do not send a wallet to an unrelated stats service for an unknown pool.
    return "";
}

static pool_data getLocalPoolData(void) {
    pool_data data;
    data.workersCount = 1;

    char value[16] = {0};
    // elapsedKHs is the hashrate sampled by runMonitor during the last second.
    suffix_string((double)elapsedKHs * 1000.0, value, sizeof(value), 0);
    data.workersHash = String(value);
    suffix_string(best_diff, value, sizeof(value), 0);
    data.bestDifficulty = String(value);
    return data;
}

static String formatPoolHashRate(JsonVariant value) {
    if (value.is<const char *>())
        return value.as<String>();

    char valueString[16] = {0};
    suffix_string(value.as<double>(), valueString, sizeof(valueString), 0);
    return String(valueString);
}

static String formatPoolDifficulty(JsonVariant value) {
    double difficulty = value.as<double>();
    if (value.is<const char *>()) {
        const char *text = value.as<const char *>();
        if (*text == '\0')
            return String("0");

        // Public Pool and other JSON APIs may provide numbers as strings.
        if (strchr("KMGTPE", text[strlen(text) - 1]) != NULL)
            return String(text);
        difficulty = strtod(text, NULL);
    }

    char valueString[16] = {0};
    suffix_string(difficulty, valueString, sizeof(valueString), 0);
    return String(valueString);
}

static bool parseCkpoolData(const String &payload, pool_data &data) {
    // CKPool returns workers as a count and hashrates as strings such as "1.2T".
    StaticJsonDocument<256> filter;
    filter["workers"] = true;
    filter["hashrate1hr"] = true;
    filter["bestshare"] = true;
    StaticJsonDocument<512> doc;
    if (deserializeJson(doc, payload, DeserializationOption::Filter(filter)))
        return false;
    if (!doc.containsKey("workers") || !doc.containsKey("bestshare"))
        return false;

    data.workersCount = doc["workers"].as<int>();
    data.workersHash = formatPoolHashRate(doc["hashrate1hr"]);
    data.bestDifficulty = formatPoolDifficulty(doc["bestshare"]);
    return true;
}

static bool parsePublicPoolData(const String &payload, pool_data &data) {
    StaticJsonDocument<300> filter;
    filter["bestDifficulty"] = true;
    filter["workersCount"] = true;
    filter["workers"][0]["sessionId"] = true;
    filter["workers"][0]["hashRate"] = true;
    StaticJsonDocument<2048> doc;
    if (deserializeJson(doc, payload, DeserializationOption::Filter(filter)))
        return false;
    if (!doc.containsKey("workersCount") && !doc.containsKey("workers"))
        return false;

    data.workersCount = doc["workersCount"].as<int>();
    const JsonArray &workers = doc["workers"].as<JsonArray>();
    double totalHashRate = 0;
    for (const JsonObject &worker : workers)
        totalHashRate += worker["hashRate"].as<double>();

    char totalHashRateString[16] = {0};
    suffix_string(totalHashRate, totalHashRateString, sizeof(totalHashRateString), 0);
    data.workersHash = String(totalHashRateString);
    data.bestDifficulty = doc.containsKey("bestDifficulty")
                              ? formatPoolDifficulty(doc["bestDifficulty"])
                              : String("0");
    return true;
}

pool_data getPoolData(void) {
    unsigned long now = millis();
    if (mPoolUpdate != 0 &&
        (unsigned long)(now - mPoolUpdate) <= UPDATE_POOL_min * 60 * 1000UL)
        return pData;

    // Resolve on every refresh so changing pools in the config takes effect.
    mPoolUpdate = now;
    poolAPIUrl = getPoolAPIUrl();

    if (WiFi.status() != WL_CONNECTED || poolAPIUrl.length() == 0) {
        pData = getLocalPoolData();
        return pData;
    }

    String btcWallet = Settings.BtcWallet;
    if (btcWallet.indexOf(".") > 0)
        btcWallet = btcWallet.substring(0, btcWallet.indexOf("."));
    if (btcWallet.length() == 0 || btcWallet == "yourBtcAddress") {
        // Do not query a public API with the factory placeholder address.
        pData = getLocalPoolData();
        return pData;
    }

    HTTPClient http;
    http.setTimeout(10000);
    try {
        Serial.println("Pool API : " + poolAPIUrl + btcWallet);
        http.begin(poolAPIUrl + btcWallet);
        int httpCode = http.GET();
        if (httpCode == HTTP_CODE_OK) {
            String payload = http.getString();
            // CKPool and public-pool-compatible APIs use different field names.
            bool parsed = payload.indexOf("\"bestshare\"") >= 0
                              ? parseCkpoolData(payload, pData)
                              : parsePublicPoolData(payload, pData);
            if (parsed) {
                Serial.println("\n####### Pool Data OK!");
            } else {
                Serial.println("\n####### Pool Data parse error; showing local stats");
                pData = getLocalPoolData();
            }
        } else {
            Serial.println("\n####### Pool Data HTTP Error; showing local stats");
            pData = getLocalPoolData();
        }
        http.end();
    } catch (...) {
        Serial.println("####### Pool Error; showing local stats");
        pData = getLocalPoolData();
        http.end();
    }
    return pData;
}
