import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_PASSWORD, CONF_USERNAME

CONF_HOST = "host"

DEPENDENCIES = ["network"]
AUTO_LOAD = ["socket", "json"]
MULTI_CONF = True

tapo_ns = cg.esphome_ns.namespace("tapo")
TapoHub = tapo_ns.class_("TapoHub", cg.PollingComponent)

CONFIG_SCHEMA = (
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(TapoHub),
            cv.Required(CONF_HOST): cv.ipv4address,
            cv.Required(CONF_USERNAME): cv.string,
            cv.Required(CONF_PASSWORD): cv.string,
        }
    )
    .extend(cv.polling_component_schema("30s"))
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    cg.add(var.set_host(str(config[CONF_HOST])))
    cg.add(var.set_username(config[CONF_USERNAME]))
    cg.add(var.set_password(config[CONF_PASSWORD]))
