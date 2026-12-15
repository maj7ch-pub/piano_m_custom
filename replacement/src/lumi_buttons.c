#include "lumi_buttons.h"

#include "lumi_fix.h"

#include <stddef.h>

void lumi_buttons_init(lumi_buttons *buttons)
{
    unsigned int i;

    if (buttons == NULL)
        return;
    for (i = 0; i < LUMI_BUTTONS; ++i)
        buttons->down[i] = 0;
    buttons->reset_held = 0;
}

/* Stock 0x0802C6AC(button, down): event 4 with its last argument 0. */
static int queue(const lumi_buttons_hooks *hooks, uint32_t button, uint32_t down)
{
    return hooks->event(hooks->context, LUMI_BUTTONS_EVENT, button, down, 0);
}

int lumi_buttons_edge(lumi_buttons *buttons, const lumi_buttons_env *env, uint32_t button, uint32_t down)
{
    const lumi_buttons_hooks *hooks;
    int status;

    if (buttons == NULL || env == NULL || env->button_down == NULL || env->button_changed == NULL ||
        env->activity == NULL || env->hooks == NULL || env->hooks->event == NULL ||
        env->hooks->factory_reset == NULL || env->hooks->overlay == NULL)
        return LUMI_KEYS_INVALID;
    hooks = env->hooks;
    if (env->tick <= 199)
        return LUMI_KEYS_OK;
    /* N10: there are three buttons; an edge of another is ignored. */
    if (button >= LUMI_BUTTONS)
        return LUMI_FIX_N10 ? LUMI_KEYS_OK : LUMI_KEYS_UNSUPPORTED;
    env->button_down[button] = (uint8_t)down;
    env->button_changed[button] = 1;
    *env->activity = env->tick; /* stock 0x08024638 */
    if (button == 0) {
        if (down != 0 && env->button_down[1] != 0 && env->button_down[2] != 0) {
            status = hooks->factory_reset(hooks->context);
            if (status != LUMI_KEYS_OK)
                return status;
            buttons->reset_held = 1;
            return LUMI_KEYS_OK;
        }
        if (down == 0 && buttons->reset_held != 0) {
            buttons->reset_held = 0;
            return LUMI_KEYS_OK;
        }
        status = queue(hooks, 0xFFFFFFFFu, down);
        if (status != LUMI_KEYS_OK)
            return status;
        status = queue(hooks, 0, down);
        if (status != LUMI_KEYS_OK)
            return status;
        buttons->down[0] = down;
        return LUMI_KEYS_OK;
    }
    if (down != 0) {
        status = hooks->overlay(hooks->context);
        if (status != LUMI_KEYS_OK)
            return status;
    }
    status = queue(hooks, button, down);
    if (status != LUMI_KEYS_OK)
        return status;
    buttons->down[button] = down;
    return LUMI_KEYS_OK;
}
