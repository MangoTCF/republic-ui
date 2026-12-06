#pragma once

struct TsmHost;

namespace live_ui {

bool drawVehicleReplacement(const TsmHost* host, void* game);
void applyVehicleReplacementRequest(const TsmHost* host, void* game);

struct VehicleReplacementPicker {
    const void* source = nullptr;
    const void* current = nullptr;
};

VehicleReplacementPicker vehicleReplacementPicker(const TsmHost* host, void* game, const void* window);
bool applyVehicleReplacementChoice(const TsmHost* host, void* game, const void* window,
                                   const VehicleReplacementPicker& picker, const void* model);

enum class VehicleImportRoute { None, Road, Rail, Sea, Air };

struct VehiclePurchasePicker {
    const void* building = nullptr;
    int currency = 0;
    int title = 0;
    bool used = false;
    VehicleImportRoute importRoute = VehicleImportRoute::None;
    bool license = false;
};

struct VehiclePurchaseTeam {
    unsigned selected = 0;
    unsigned maximum = 0;
};

enum class VehiclePurchaseStatus {
    Unsupported, Unavailable, InsufficientFunds, Available, NoCustomsConnection, CustomsFull, AlreadyLicensed
};
enum class VehicleImportAccess { Unsupported, NoConnection, Available };

struct VehiclePurchaseQuote {
    double amount = 0;
    VehiclePurchaseStatus status = VehiclePurchaseStatus::Unsupported;
    double rub = 0;
    double usd = 0;
};

struct UsedVehicleOffer {
    double price = 0;
    double wear = 0;
    double ageYears = 0;
    bool valid = false;
};

bool usedVehiclePurchaseContext(const TsmHost* host, void* game, const void* building, int currency);
bool railOfficeVehiclePurchaseContext(const TsmHost* host, void* game, const void* building, unsigned currency);
int usedVehiclePurchaseNotice(const TsmHost* host, void* game, const void* building, int currency);
bool usedVehiclePurchaseAvailable(const TsmHost* host, void* game, const void* building, int currency);
bool openUsedVehiclePurchase(const TsmHost* host, void* game, const void* building, const void* parent, int currency);
UsedVehicleOffer usedVehicleOffer(const TsmHost* host, void* game, const VehiclePurchasePicker& picker,
                                 const void* definition);

VehiclePurchasePicker vehiclePurchasePicker(const TsmHost* host, void* game, const void* window);
VehicleImportAccess vehicleImportAccess(const TsmHost* host, void* game, const void* window,
                                        const void* building, unsigned currency, bool recheck = false);
VehiclePurchaseTeam vehiclePurchaseTeam(const TsmHost* host, const void* definition);
bool cycleVehiclePurchaseTeam(const TsmHost* host, void* game, const void* window, const void* definition);
bool vehiclePurchaseCandidate(const TsmHost* host, void* game, const VehiclePurchasePicker& picker,
                              const void* definition);
double vehiclePurchasePrice(const TsmHost* host, void* game, const VehiclePurchasePicker& picker,
                            const void* definition);
VehiclePurchaseQuote vehiclePurchaseQuote(const TsmHost* host, void* game, const VehiclePurchasePicker& picker,
                                         const void* definition);
bool applyVehiclePurchaseChoice(const TsmHost* host, void* game, const void* window,
                                const VehiclePurchasePicker& picker, const void* definition);

} // namespace live_ui
