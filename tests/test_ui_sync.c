/* Regression and stress tests for the host selection display sync helpers. */
#include "ui_sync.h"

#include <stdio.h>
#include <string.h>
#include <time.h>
#include <wchar.h>

#define PF_UI_STRESS_ENTRIES 8u

static int failures;

static void check(int cond, const char *what)
{
    if (cond) {
        printf("ok   %s\n", what);
    } else {
        printf("FAIL %s\n", what);
        failures++;
    }
}

typedef struct {
    const wchar_t *host;
    const wchar_t *port;
    const wchar_t *expected;
} endpoint_case;

static void test_endpoint_format(void)
{
    static const endpoint_case cases[] = {
        {L"beta.example", L"2200", L"beta.example:2200"},
        {L"alpha.example", L"2222", L"alpha.example:2222"},
        {L"hint.example", L"2201", L"hint.example:2201"},
        {L"192.168.1.10", L"22", L"192.168.1.10:22"},
        {L"", L"2200", L"127.0.0.1:2200"},
        {L"beta.example", L"", L"beta.example:22"},
        {L"", L"", L"127.0.0.1:22"},
        {NULL, NULL, L"127.0.0.1:22"},
    };
    int before = failures;

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        wchar_t out[320];

        out[0] = L'x';
        pf_ui_format_endpoint(cases[i].host, cases[i].port, out,
                              sizeof(out) / sizeof(out[0]));
        if (wcscmp(out, cases[i].expected) != 0) {
            printf("FAIL endpoint case %zu: got %ls\n", i, out);
            failures++;
        }
    }
    check(failures == before,
          "endpoint formatting matches selected addresses and defaults");
}

static void test_endpoint_bounds(void)
{
    wchar_t small[8];
    wchar_t one[1] = {L'x'};

    pf_ui_format_endpoint(L"very-long-host.example", L"2222", small, 8);
    check(wcslen(small) == 7 && small[7] == L'\0',
          "endpoint formatting truncates safely");
    pf_ui_format_endpoint(L"beta.example", L"2200", one, 1);
    check(one[0] == L'\0', "endpoint formatting handles one-character buffer");
    pf_ui_format_endpoint(L"beta.example", L"2200", NULL, 0);
    pf_ui_format_endpoint(L"beta.example", L"2200", small, 0);
    check(1, "endpoint formatting ignores null or zero-size output");
}

static void test_selection_sync_mask(void)
{
    unsigned mask = pf_ui_host_select_sync();

    check((mask & PF_UI_SYNC_RAIL) != 0,
          "selection invalidates the connection form");
    check((mask & PF_UI_SYNC_HERO) != 0,
          "selection invalidates the hero endpoint card");
    check(mask == (PF_UI_SYNC_RAIL | PF_UI_SYNC_HERO),
          "selection invalidates exactly the form and hero regions");
}

static void test_selection_sync_stress(void)
{
    static const endpoint_case entries[PF_UI_STRESS_ENTRIES] = {
        {L"hint.example", L"2201", L"hint.example:2201"},
        {L"alpha.example", L"2222", L"alpha.example:2222"},
        {L"beta.example", L"2200", L"beta.example:2200"},
        {L"gamma.example", L"2299", L"gamma.example:2299"},
        {L"delta.example", L"2300", L"delta.example:2300"},
        {L"epsilon.example", L"2301", L"epsilon.example:2301"},
        {L"zeta.example", L"2302", L"zeta.example:2302"},
        {L"eta.example", L"2303", L"eta.example:2303"},
    };
    const unsigned iterations = 500000u;
    unsigned state = 0x12345678u;
    unsigned long long checked = 0;
    clock_t start = clock();

    for (unsigned i = 0; i < iterations; i++) {
        unsigned item;
        wchar_t out[320];
        unsigned mask;

        state = state * 1664525u + 1013904223u;
        item = (state >> 16) % PF_UI_STRESS_ENTRIES;
        pf_ui_format_endpoint(entries[item].host, entries[item].port, out,
                              sizeof(out) / sizeof(out[0]));
        mask = pf_ui_host_select_sync();
        if (wcscmp(out, entries[item].expected) != 0 ||
            (mask & (PF_UI_SYNC_RAIL | PF_UI_SYNC_HERO)) !=
                (PF_UI_SYNC_RAIL | PF_UI_SYNC_HERO)) {
            printf("FAIL stress iteration %u\n", i);
            failures++;
            break;
        }
        checked++;
    }
    check(checked == iterations,
          "500000 host selections keep endpoint and sync mask consistent");
    printf("stress: %llu selections in %.1f ms\n", checked,
           (double)(clock() - start) * 1000.0 / CLOCKS_PER_SEC);
}

int main(void)
{
    test_endpoint_format();
    test_endpoint_bounds();
    test_selection_sync_mask();
    test_selection_sync_stress();
    if (failures == 0)
        printf("all ui_sync tests passed\n");
    else
        printf("%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
