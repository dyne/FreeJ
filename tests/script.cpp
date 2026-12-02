#include <context.h>
#include <jsparser.h>

#include <cstdio>
#include <cstdlib>

int main() {
    Context context;
    if (!context.js) {
        std::fputs("FreeJ did not initialize its JavaScript interpreter\n", stderr);
        return EXIT_FAILURE;
    }

    const char script[] = "if ([1, 2, 3].join('-') !== '1-2-3') throw Error('join failed');";
    return context.js->parse(script) ? EXIT_SUCCESS : EXIT_FAILURE;
}
