/* Holy D Compiler
 * A recreation of Terry A. Davis' (Rest in Peace) Holy C compiler.
 * For the D programming language.
 */

#include "driver/cli.h"
#include "driver/driver.h"

int main(int argc, char **argv) {
  HDOptions options;
  switch (HDParseOptions(argc, argv, &options)) {
  case HD_CLI_PROCEED:
    return HDDriverRun(&options);
  case HD_CLI_EXIT_OK:
    return 0;
  case HD_CLI_EXIT_ERROR:
    break;
  }
  return 1;
}
