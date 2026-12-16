#define _POSIX_C_SOURCE 200809L
#include "log_period.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

static void contains(const char *value) {
  char text[160]; log_period_format(text, sizeof(text));
  if (!strstr(text, value)) { fprintf(stderr, "Expected %s in %s\n", value, text); abort(); }
}
static FILE *csv(bool comments, const char *start, const char *end, int rows) {
  FILE *f = tmpfile(); assert(f);
  if (comments) assert(log_period_write(f, false, start) == 0);
  fputs("# temp_upper=28.75,temp_lower=-5.25\n", f);
  fputs("timestamp,temp,humidity,temp_alert,humid_alert\n", f);
  for (int i = 0; i < rows; ++i)
    fprintf(f, "2026-10-26 %02d:%02d:%02d,23.1,53,,\n", i/3600, i/60%60, i%60);
  if (comments && end) assert(log_period_write(f, true, end) == 0);
  fflush(f); rewind(f); return f;
}
int main(void) {
  assert(log_period_valid_stamp("2026-10-26 14:32:08"));
  assert(log_period_valid_stamp("2028-02-29 23:59:59"));
  const char *invalid[] = {NULL,"","1970-01-01 00:00:00","2026-02-29 00:00:00",
      "2026-13-01 00:00:00","2026-10-26 24:00:00","2026-10-26 14:60:00",
      "2026-10-26 14:32:60","2026-10-26 14:32:08 junk","2026-1a-26 14:32:08"};
  for (unsigned i=0; i<sizeof(invalid)/sizeof(invalid[0]); ++i)
    assert(!log_period_valid_stamp(invalid[i]));
  FILE *f = csv(true,"2026-10-26 14:32:08","2026-10-27 00:00:09",1901);
  fseek(f,17,SEEK_SET); long before=ftell(f);
  log_period_select(f,"complete.csv"); assert(ftell(f)==before);
  contains("Start  2026-10-26 14:32:08"); contains("End   2026-10-27 00:00:09");
  fclose(f);
  f=csv(false,NULL,NULL,1901);log_period_select(f,"old.csv");
  contains("Data  2026-10-26 00:00:00");contains("to     2026-10-26 00:31:40");fclose(f);
  f=csv(true,"", "", 0);log_period_select(f,"ID_000001-nosync.csv");
  contains("Start  Time not set");contains("End   Time not set");fclose(f);
  f=csv(true,"2026-10-26 14:32:08",NULL,10);log_period_select(f,"interrupted.csv");
  contains("End   Not recorded");fclose(f);
  f=csv(true,"2026-10-26 14:32:08",NULL,0);
  fseek(f,0,SEEK_END);fputs("# chillog.end=2026-10-26 14:33:08",f);fflush(f);rewind(f);
  log_period_select(f,"truncated.csv");contains("End   Not recorded");fclose(f);
  log_period_begin("/storage/logs/new.csv","2026-10-26 14:32:08");contains("Recording...");
  f=csv(false,NULL,NULL,2);log_period_select(f,"old.csv");
  log_period_sample("2026-10-26 15:00:08");contains("Data  2026-10-26 00:00:00");
  log_period_select(f,"new.csv");contains("Start  2026-10-26 14:32:08");contains("Recording...");
  log_period_finish("2026-10-26 15:47:21",true);contains("End   2026-10-26 15:47:21");fclose(f);
  log_period_begin("/storage/logs/unsynced.csv",NULL);contains("Start  Time not set");
  log_period_sample("1970-01-01 00:01:10");log_period_finish(NULL,false);contains("Not recorded");
  log_period_clear_selection();contains("No recording selected");
  puts("PASS: strict calendar validation; start/stop seconds; >500-row tail; legacy sample bounds; unknown/partial/interrupted times; active vs historical selection; FILE position preserved.");
}
