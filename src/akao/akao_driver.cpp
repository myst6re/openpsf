#include "akao_driver.h"
#include "ff7/ff7_driver.h"
#include "ff8/ff8_driver.h"

std::unique_ptr<AkaoDriverBase> akao_create_driver(AkaoDriver driver)
{
    switch (driver) {
    case AkaoDriver::FF7:
        return std::unique_ptr<AkaoDriverBase>(new ff7::Driver());
    case AkaoDriver::FF8:
        return std::unique_ptr<AkaoDriverBase>(new ff8::Driver());
    case AkaoDriver::None:
        break;
    }

    return nullptr;
}
