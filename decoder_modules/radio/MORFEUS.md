# Automatic moRFeus tuning in Radio

## Operating the mixer

1. Select your SDR and its input mode. Set **Source → Offset mode** to **None** and stop any Rigctl panadapter session.
2. Connect the antenna to moRFeus RF IN and RF OUT to the intended SDR input. Select **Mixer** on the moRFeus.
3. Open **Radio → moRFeus**. The panel reads status over USB. Use **Scan USB** after reconnecting. If several devices match, select a USB path.
4. Check **Min MHz**, **Max MHz** and **IF MHz**. Min and Max describe the SDR's direct coverage. IF is where the converted signal should land. Values are editable and saved by source and mode. Other SDRs can use a custom range.
5. Choose **Track this VFO** before entering an out-of-range frequency. This enables LO writes for that Radio instance. The SDR++ dial shows the desired RF. Tracking continues when the menu is hidden.

By default, an in-range signal uses the SDR directly and sends no LO command. **Bypass the mixer physically** for direct reception. SDR++ cannot switch the antenna path. Select **Always use mixer** if the mixer stays inline and you want conversion inside the SDR's native range too.

The RTL-SDR tuner and RX888 VHF profiles start at a 270 MHz IF. At 5,000 MHz RF this gives 4,730 MHz LO. The RX888 HF profile uses half the ADC clock as its upper limit, with a 32 MHz IF at a 128 MHz clock. The same 5,000 MHz RF then gives 4,968 MHz LO. A clock or input mode that cannot receive a 30 MHz or higher IF has no overlap with the specified mixer output range. Radio reads the selected mode and leaves direct sampling, input, ADC clock, mixer mode, current and bias tee unchanged.

The receiver center compensates for the Radio VFO offset. For example, a VFO 1 MHz above the waterfall center puts the SDR center at 269 MHz for a 270 MHz low-side IF. Center tuning keeps that offset at zero. The planner prefers the difference between RF and IF, using the sum output for upconversion. When the difference is too small it tries high-side injection and automatically corrects spectrum inversion. The user's Invert IQ preference is preserved.

The [moRFeus v1.6 data sheet](https://www.hb9afo.ch/articles/moRFeus/moRFeus_Data_Sheet_v1.6_v2_web.pdf) specifies 30–6,000 MHz at the RF ports and 85–5,400 MHz for the LO. Invalid plans pause updates. For example, a 6,000 MHz signal requires an IF of at least 600 MHz. A lost connection or failed readback stops tracking. **Stop tracking** releases the receiver at its last physical center and leaves the LO at its last setting. Tracking is never saved or automatically rearmed.

## Build and verify

Build the core and Radio together from this revision. Desktop CMake enables the panel when HIDAPI 0.12 or later is found. Use the HIDAPI CMake package or pkg-config. The macOS backend requires hidapi_darwin.h. Check the configure output for `Radio: moRFeus tracking enabled`. Include the HIDAPI dylib in the macOS bundle and verify the installed Radio plug-in resolves it from the bundle. Use `-DRADIO_MORFEUS=OFF` to omit the feature.

With `-DBUILD_TESTING=ON`, the following tests exercise synthetic USB reports and the real SDR++ GUI tuning path with simulated sources. They do not open hardware.

```sh
cmake --build build --target radio radio_morfeus_test radio_morfeus_panel_test
ctest --test-dir build/decoder_modules/radio --output-on-failure
```

For a hardware check, compare the initial four status fields to the LCD before enabling tracking. Verify the calculated LO and actual readback on a known signal, then check VFO-only movement, return to direct reception, and unplug/reconnect with tracking off.
