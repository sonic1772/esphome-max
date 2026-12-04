"""Einrichtung: Auswahl der ESPHome-Funkbrücke (Gerät mit api_bridge: true)."""

from __future__ import annotations

from typing import Any

import voluptuous as vol

from homeassistant.config_entries import ConfigFlow, ConfigFlowResult

from .const import CONF_SERVICE_PREFIX, DOMAIN

SUFFIX = "_max_send"


class MaxConfigFlow(ConfigFlow, domain=DOMAIN):
    VERSION = 1

    async def async_step_user(self, user_input: dict[str, Any] | None = None) -> ConfigFlowResult:
        services = self.hass.services.async_services().get("esphome", {})
        prefixes = sorted(name[: -len(SUFFIX)] for name in services if name.endswith(SUFFIX))
        configured = {e.data[CONF_SERVICE_PREFIX] for e in self._async_current_entries()}
        prefixes = [p for p in prefixes if p not in configured]
        if not prefixes:
            return self.async_abort(reason="no_bridge")

        if user_input is not None:
            prefix = user_input[CONF_SERVICE_PREFIX]
            await self.async_set_unique_id(prefix)
            self._abort_if_unique_id_configured()
            return self.async_create_entry(title=f"MAX! über {prefix}", data={CONF_SERVICE_PREFIX: prefix})

        return self.async_show_form(
            step_id="user",
            data_schema=vol.Schema({vol.Required(CONF_SERVICE_PREFIX, default=prefixes[0]): vol.In(prefixes)}),
        )
