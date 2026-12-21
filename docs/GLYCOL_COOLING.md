# Glycol cooling algorithms

In glycol mode, BrewPi controls beer temperature by switching a glycol pump (the
cooling relay) on and off. Glycol systems respond late: cold glycol already in
the jacket or coil keeps pulling heat out of the beer for minutes after the pump
stops. A thermostat that waits until the beer reaches the setpoint therefore
undershoots it. Both cooling algorithms deal with this by stopping the pump early
and learning, from the beer temperature alone, how much cooling each pump run
delivers.

The firmware contains two algorithms, selected at runtime:

| UI label | Saved value | Version identifier | Source |
| --- | --- | --- | --- |
| Predictive coast (default) | `predictive_coast` | `predictive-coast-v1` | [`PredictiveCoastController.cpp`](../src/PredictiveCoastController.cpp) |
| Pulse-dose (Adaptive Pulse) | `pulse_dose` | `adaptive-pulse-dose-v1` | [`AdaptiveDoseController.cpp`](../src/AdaptiveDoseController.cpp) |

- **Predictive Coast** extrapolates the current cooling trend over a learned
  *coast duration* and stops the pump once that extrapolation reaches the
  setpoint. Far from the setpoint it allows continuous pumping.
- **Adaptive Pulse** learns how many degrees one second of pumping removes, then
  applies a dose sized to half the remaining error and waits to see the result.

Glycol heating is a separate PID controller described in
[Glycol heating](GLYCOL_HEATING.md). Heating and cooling are mutually exclusive.

## Inputs and units

Each algorithm uses only:

- the beer sensor's raw cached reading (not BrewPi's filtered temperature),
- the beer setpoint,
- a monotonic clock, and
- its own pump command history.

No glycol temperature, flow rate or fridge sensor is used. A fridge/chamber sensor
assigned in glycol mode appears in diagnostics only.

All calculations use degrees Celsius and seconds, whatever display unit is
selected. [`GlycolMode.cpp`](../src/GlycolMode.cpp) decodes BrewPi's fixed-point
temperatures as `(value - C_OFFSET) / 512`. Thresholds below are given in °C with
the °F difference in parentheses.

## Shared measurements

Both algorithms run once per second and pass each sample through the same
measurement helper,
[`GlycolCoolingMeasurements.h`](../src/GlycolCoolingMeasurements.h):

- **Temperature `T`**: the mean of the samples from the last 12 seconds
  (inclusive, so 13 samples at 1 Hz).
- **Rate `r`**: the least-squares slope, in °C/s, of the samples from the last
  90 seconds.

The rate is reported as **zero** until it is trustworthy. That requires 90 seconds
of samples since the measurements were last cleared, a retained window that
spans at least 88 seconds, and at least three samples. This prevents a few
quantized probe readings (a DS18B20 steps in 0.0625 °C increments) from implying a
very large rate. Because faults, heating, and algorithm switches clear the
measurements, each of them is followed by 90 seconds in which `r = 0`. During that
time, the predicted endpoint equals the current temperature.

The helper uses fixed-size buffers. If a buffer overflows, for example because
the caller feeds samples faster than 1 Hz, the controller turns the pump off and
reports a fault.

## Common cycle

Both algorithms follow the same three-phase cycle:

```
          error > margin and endpoint > setpoint
  IDLE ─────────────────────────────────────────▶ COOL (pump ON)
    ▲                                                │
    │ observation complete                           │ any stop condition
    │ (learning update)                              ▼
    └─────────────────────────────────────────── COAST (pump OFF, observing)
```

- **IDLE**: the pump is off. A run starts when the beer is warmer than the
  setpoint by more than 0.04 °C (0.072 °F) *and* the predicted endpoint is still
  above the setpoint.
- **COOL**: the pump runs for at most the *pulse budget* calculated at the start.
  An infinite budget is continuous cooling. The pump stops early when any of
  these is true:
  - the predicted endpoint is at or below the setpoint,
  - the mean temperature `T` is at or below the setpoint, or
  - the raw reading is at least 0.04 °C below the setpoint.
- **COAST**: the pump stays off while the controller watches the delayed
  response. The observation ends after at least **450 s** once
  `|r| ≤ 0.00005 °C/s` (about 0.18 °C or 0.32 °F per hour), or after **2,400 s**
  regardless of the rate. The algorithm then updates its learned values and
  returns to IDLE. It can start another run on the same tick.

The pump therefore stays off for **7.5–40 minutes after every run**. This is
intentional. Each learning update needs the complete delayed response, and the
setpoint is approached in a few measured steps instead of a fast series of
short runs.

The pump's minimum ON and minimum OFF times are each 2 seconds. A fault can
shorten an ON interval, but every restart still waits the minimum OFF time
after the actual OFF edge.

### Faults, setpoint changes, and interruptions

- **Sensor fault, invalid setpoint, or disabled control**: the pump stops
  immediately (`DISABLED_OR_SENSOR_FAULT`). The current observation is discarded
  and the measurements are cleared. Learned values are kept.
- **Setpoint change**: the current observation is discarded and the phase returns
  to IDLE. If the pump is running, it finishes its minimum ON time
  (`SETPOINT_CHANGE_WAIT`), stops, and control replans against the new setpoint.
  The measurement windows are kept.
- **Heating, mode changes, and Chill Tests**: the cooling core is inhibited (see
  [Integration with glycol mode](#integration-with-glycol-mode)). Inhibition
  behaves like a fault stop: the observation is discarded and learned values
  are kept.

The firmware never trains on an interrupted run.

## Predictive Coast

Predictive Coast learns two values:

| Learned value | Initial | Limits | Meaning |
| --- | --- | --- | --- |
| `coast_s` | 300 s | 90–1,800 s | How many seconds of the shutoff cooling rate the beer keeps falling after the pump stops |
| `budget_gain` | 0.03 °C per pump-second | ≥ 0.00005 | Total temperature drop per second of pumping, used to size short runs near the target |

### Predicted endpoint

```
predicted_endpoint = T + min(r, 0) * coast_s
```

If the beer is cooling, this estimates where it will settle once the pump stops.
If the rate is zero or the beer is warming, the predicted endpoint equals `T`.

### Starting a run

A run starts from IDLE when `T - setpoint > 0.04 °C` and
`predicted_endpoint > setpoint`. The pulse budget depends on the error:

```
error = T - setpoint
if error < 1.0 °C (1.8 °F):
    budget = max(2 s, 0.5 * error / budget_gain)
    if budget > 120 s: budget = continuous
else:
    budget = continuous
```

Near the target, the run is sized to remove about half the error, using the
learned gain. A large error, or a weak learned gain that would require more than
two minutes of pumping, gives continuous cooling. The `GLYCOL_FULL_COOLING` state
shows continuous cooling. It uses the same stop conditions as a short run, so
continuous cooling usually ends when the predicted endpoint reaches the
setpoint.

Example with defaults: with the setpoint at 18.0 °C and `T = 18.5 °C`, the budget
is `0.5 * 0.5 / 0.03 ≈ 8.3 s`. If the learned gain later falls to 0.002 °C/s, the
same error needs 125 s and runs as continuous cooling.

### Learning

At the end of each COAST observation, using the temperature `T_end` at the **end**
of the observation (not its minimum):

1. **Coast duration**. If the rate at shutoff `r_off` was below −0.00005 °C/s and
   the beer fell at least 0.04 °C after shutoff:

   ```
   observed = clamp((T_off - T_end) / -r_off, 90, 1800)
   coast_s += 0.3 * (observed - coast_s)
   ```

   `observed` is how many seconds of the shutoff rate the post-shutoff drop
   represents.

2. **Budget gain**. If the pump ran at least its minimum ON time:

   ```
   observed = max(0.00005, (T_start - T_end) / actual_on_s)
   budget_gain += 0.5 * (observed - budget_gain)
   ```

   The total drop since pump start is divided by the actual ON time. Passive
   warming during the observation is not subtracted, so the gain is an empirical
   response for this fermenter rather than a physical constant.

`learningUpdates` counts coast updates and `responseUpdates` counts gain updates.

## Adaptive Pulse (pulse-dose)

Adaptive Pulse learns a single value:

| Learned value | Initial | Limits | Meaning |
| --- | --- | --- | --- |
| `gain` | 0.03 °C per pump-second | 0.00005–0.5 | Largest temperature drop produced per second of pumping |

### Predicted endpoint

Adaptive Pulse uses a fixed 120-second horizon rather than a learned one:

```
predicted_endpoint = T + min(r, 0) * 120
```

This endpoint only stops an over-long dose and blocks a restart while the beer is
still falling quickly. It is not used to size doses.

### Starting a dose

A dose starts from IDLE when `T - setpoint > 0.04 °C` and
`predicted_endpoint > setpoint`. Its length depends on whether the controller
has learned a gain yet:

```
error = T - setpoint
if no learning updates yet:
    dose = 30 s if error > 2.0 °C (3.6 °F), else 4 s   # initial probe
else:
    dose = 0.5 * error / gain
if dose >= 900 s: dose = continuous
else:             dose = max(min_on_s, dose)
```

The first dose is a short probe that measures the system. Later doses aim to
remove half the remaining error. The 50% target leaves room for an
underestimated delayed response. A dose of 15 minutes or more becomes continuous
cooling (`GLYCOL_FULL_COOLING`), which still uses the normal stop conditions.

Example: with a learned gain of 0.01 °C/s and an error of 0.4 °C, the dose is
`0.5 * 0.4 / 0.01 = 20 s`.

### Learning

During COAST, the controller tracks the lowest mean temperature `T_min`. When the
observation ends, if the pump ran at least its minimum ON time:

- **Measurable response** (`T_start - T_min ≥ 0.03125 °C`, half a DS18B20 step):

  ```
  observed = clamp((T_start - T_min) / actual_on_s, 0.00005, 0.5)
  alpha    = 1.0 for the first update, otherwise 0.5
  gain    += alpha * (observed - gain)
  ```

  The first measured dose replaces the initial guess entirely.

- **No measurable response, with the beer still more than 0.125 °C (0.225 °F) above
  the setpoint**: the gain is halved (down to the 0.00005 floor), which doubles the
  next dose. Repeated weak doses therefore grow geometrically until one produces
  a measurable drop.

`learningUpdates` counts both kinds of update.

## Comparison

| | Predictive Coast | Adaptive Pulse |
| --- | --- | --- |
| Stop prediction | Learned coast duration | Fixed 120 s horizon |
| Learned values | Coast duration and budget gain | Dose gain |
| Gain measured from | Temperature at the end of the observation | Minimum temperature during the observation |
| Large errors | Continuous at ≥ 1 °C error | Continuous when the dose is ≥ 900 s; the first run is a 4 s or 30 s probe |
| Untrained start | Uses the initial 300 s coast and 0.03 gain | Probes, then replaces the initial gain with the first measurement |
| No response | Gain falls toward the measured value | Gain halves while the error exceeds 0.125 °C |

Predictive Coast pulls a large error down quickly and relies on the coast
prediction to stop in time. Adaptive Pulse approaches the setpoint in measured
steps, so it is slower from far away but less dependent on a single trend
extrapolation.

## Integration with glycol mode

[`GlycolMode.cpp`](../src/GlycolMode.cpp) connects the algorithms to the
controller in beer-constant and beer-profile modes. Fridge-constant mode is
redirected to beer-constant while glycol mode is enabled.

- **Decision rate**: the active algorithm receives one sample per second.
  Extra calls from UI setters keep the last command and do not add samples.
- **Clock**: the wrapping 32-bit millisecond counter is extended into a
  monotonic elapsed clock, so timing remains valid across the millisecond wrap.
  An invalid or backwards clock fails OFF.
- **Heating priority**: heating can start only while glycol cooling is idle
  (`GLYCOL_IDLE`). It cannot start during a COOL run or a COAST observation, so
  an undershoot is handled after the observation ends. While heating, the cooling
  core is inhibited.
- **Heat-to-cool guard**: for `MIN_SWITCH_TIME` after heating (and after boot),
  the cooling core is inhibited *before* it is called. It can therefore never
  learn from a pump run that the guard blocked. The public state is
  `WAITING_TO_COOL` if the beer is above the setpoint.
- **States**: the core's phase maps to the glycol runtime state as follows:
  COOL → `GLYCOL_COOLING` or `GLYCOL_FULL_COOLING`, COAST → `GLYCOL_COASTING`,
  and everything else → `GLYCOL_IDLE`. The public BrewPi state is
  `COOLING_MIN_TIME`, then `COOLING` while the pump runs, and `IDLE` while it is off.
- **Manual test mode and Chill Tests**: these control the outputs directly. When
  they hand control back, the controller calls `externalOff()`, which starts a
  conservative minimum OFF interval because the cores did not see those relay
  edges. Learned values are kept. Chill Test controller runs use separate
  controller instances with fresh estimates and do not change the brewing
  tuning; see [Contribute a glycol Chill Test](GLYCOL_DATA_COLLECTION.md).

## Selecting and switching algorithms

In the web UI's **Controller Settings**, enable **Glycol Mode** and choose
**Glycol cooling algorithm**. The choice is saved with the extended settings
(`glycolCoolingAlgorithm`) and survives reboot. Configurations without this
setting use Predictive Coast.

[`GlycolCoolingController`](../src/GlycolCoolingController.cpp) holds both
algorithms and owns the shared relay edge. Only the active algorithm receives
samples. The two algorithms keep separate learned values and never copy values
between them. A switch made during control works like this:

1. If the pump is on, it finishes the current minimum ON time
   (`ALGORITHM_SWITCH_WAIT`) and stops.
2. Both cores are inhibited. Incomplete observations and measurement windows are
   discarded.
3. The new algorithm cannot start the pump until the minimum OFF time has
   passed since the actual shared OFF edge.

Saving the same algorithm again changes nothing. A selection that is already in
place at boot does not trigger a handoff. Switching cannot stop cooling that
continues after the pump turns off.

## Saving learned tuning

[`GlycolTuning.cpp`](../src/GlycolTuning.cpp) saves the learned values for both
algorithms in `/glycolTuning.json`. Predictive Coast saves its coast duration and
budget gain with their counters. Adaptive Pulse saves its gain and counter. The
file is written to a temporary file, synced, and renamed, so an interrupted save
keeps the previous snapshot.

- A save is attempted only while both the heating and cooling outputs are off.
- A save happens only when a learned value differs from the saved snapshot.
  A change in counters alone does not trigger one.
- With no valid saved snapshot, the first change is saved as soon as the outputs
  are off. Later saves are at least 30 minutes apart, timed by uptime. Loading a
  snapshot at boot also starts a 30-minute wait.
- A failed write is retried after 30 seconds.
- A missing, malformed, or out-of-range record, or a record with an unrecognized
  version or algorithm identifier, is ignored and the defaults are used.

Learning continues in RAM between saves. A reboot loses unsaved changes. Pump
state, measurement windows, and incomplete observations are never restored.

## Diagnostics

**Selection API**: `GET /api/extended/` returns `glycolCoolingAlgorithm`.
`PUT /api/extended/` with `{"glycolCoolingAlgorithm":"pulse_dose"}` changes it.
Partial updates are supported. Unrecognized names and non-string values are
rejected.

**Live state**: `GET /api/cv/` and the Telnet `v` response include a `glycolCooling`
object when glycol mode is enabled:

| Field | Meaning |
| --- | --- |
| `algorithm`, `selection`, `requestedSelection`, `switchPending` | Active version, active choice, saved choice, and whether a switch is still in progress |
| `phase` | `IDLE`, `COOL`, `COAST`, `SETPOINT_CHANGE_WAIT`, `ALGORITHM_SWITCH_WAIT`, `DISABLED_OR_SENSOR_FAULT` |
| `pumpOn`, `fullCooling` | Pump command; whether the run is continuous |
| `rawC`, `temperatureC`, `rateCPerSecond`, `setpointC` | Raw input, 12 s mean, 90 s slope, and setpoint, all in °C |
| `predictedEndpointC` | The active algorithm's predicted endpoint |
| `pulseBudgetSeconds` | Current budget; `null` means continuous |
| `actualOnSeconds`, `lastCompletedOnSeconds`, `coastAgeSeconds` | Current ON time, the last completed run, and time since the pump turned off |
| `coastSeconds`, `budgetGainCPerPumpSecond`, `responseUpdates` | Predictive Coast learned values |
| `gainCPerPumpSecond` | Adaptive Pulse learned gain |
| `learningUpdates` | Learning counter for the active algorithm |
| `minOnSeconds`, `minOffSeconds` | Relay minimums |
| `sensorValid`, `sensorConnected`, `sensorFailedReads`, `glycolRawC`, `coolerActive`, `heaterActive`, `lightActive`, `uptimeMillis` | Sensor and actuator health. `glycolRawC` is diagnostic only. |

`GET /api/cc/` and the Telnet `c` response include `glycolCoolingConfig`, which
lists the active algorithm's configuration constants. These are compile-time
defaults in `PredictiveCooling::Config` and `AdaptiveCooling::Config`, and cannot
be changed at runtime.

**Transition log**: builds with `ENABLE_GLYCOL_LOGGING` append a row to
`/glycol_log.csv` on every glycol state or algorithm change. Each row records the
temperature, setpoint, rate, ON duration, learned values, budget, and predicted
endpoint. Values that do not apply are written as `nan`, and continuous budgets
as `inf`. The log rotates to `/glycol_log.archived.csv` at about 30 KB.

Each completed observation also produces telemetry with a sequence number and
end reason: `RateCondition`, `CoastTimeLimit`, `RateUnqualified` (the rate window
had gaps), or `Interrupted`. Chill Tests use it. It never affects pump commands.

## Verification

The portable cores and their integration are covered by the native regression
suite:

```sh
python3 tests/run_native.py
```

The relevant suites are `predictive_coast_core`, `adaptive_dose_core`,
`glycol_cooling_measurements`, `glycol_cooling_selector`, `cooling_observations`,
`glycol_tuning`, `cooling_selector_settings` and `predictive_coast_integration`.
The integration suite exercises both algorithms despite its directory name.
`predictive_coast_parity` and `adaptive_dose_parity` replay each core against the
original Chillsim reference controllers; see their READMEs. These are host-side
tests. They do not measure GPIO timing or real thermal performance.
