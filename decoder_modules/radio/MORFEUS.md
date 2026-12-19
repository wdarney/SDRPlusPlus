# Automatic moRFeus tuning in Radio

## Operating the mixer

1. Select your SDR and its input mode. Set **Source → Offset mode** to **None** and stop any Rigctl panadapter session.
2. Connect the antenna to moRFeus RF IN and RF OUT to the intended SDR input. Select **Mixer** on the moRFeus.
3. Open **Radio → moRFeus**. If several devices match, select a USB path. Use **Scan USB** after reconnecting or changing the mixer settings. A scan reads the settings once and finishes on the LO frequency page. While idle, Radio checks USB presence without reading registers.
4. Check **Min MHz**, **Max MHz** and **IF MHz**. Min and Max describe the SDR's direct coverage. IF is the desired receiver center during conversion. Values are editable and saved by source and mode. Other SDRs can use a custom range.
5. Choose **Track this VFO** before entering an out-of-range frequency. This enables LO writes for that Radio instance. The SDR++ dial and waterfall show RF automatically. Tracking continues when the menu is hidden.

By default, an in-range signal uses the SDR directly and sends no LO command. **Bypass the mixer physically** for direct reception. SDR++ cannot switch the antenna path. Select **Always use mixer** if the mixer stays inline and you want conversion inside the SDR's native range too.

The RTL-SDR tuner and RX888 VHF profiles start at a 270 MHz IF. At 5,000 MHz RF this gives 4,730 MHz LO. The RX888 HF profile uses half the ADC clock as its upper limit, with a 32 MHz IF at a 128 MHz clock. The same 5,000 MHz RF then gives 4,968 MHz LO. A clock or input mode that cannot receive a 30 MHz or higher IF has no overlap with the specified mixer output range. Radio reads the selected mode and leaves direct sampling, input, ADC clock, mixer mode, current and bias tee unchanged.

## Reading the waterfall

Entering a distant frequency centers the converted spectrum on the requested RF. In normal tuning mode, moving the Radio VFO inside that spectrum leaves the LO and receiver center unchanged. Panning the captured spectrum or using center tuning moves the LO. Keep **Source → Offset mode** at **None** so the conversion is applied once.

For low-side conversion, subtract the selected **IF MHz** from the RF center to get the LO. These RTL-SDR and RX888 VHF examples use the same mixer mode.

| Waterfall RF center | IF MHz | Target LO |
| --- | ---: | --- |
| 2,400 MHz | 1270 | 1,130 MHz |
| 2,408 MHz | 1270 | 1,138 MHz |
| 2,408 MHz | 1278 | 1,130 MHz |
| 2,408 MHz | 270 | 2,138 MHz |

For upconversion Radio uses the sum output. When the difference is too small it tries high-side injection and automatically corrects spectrum inversion. The user's Invert IQ preference is preserved.

Radio checks mixer mode before writing and monitors the LO during conversion. The [moRFeus user guide](https://www.mouser.com/pdfdocs/moRFeus_User_Guide_v16_v2_web.pdf) lists a frequency-dependent step of 1.5–3 Hz. Radio accepts readback within 3 Hz of the target and trims the receiver center by the difference, within the receiver and mixer limits. For example, an LO reading 1 Hz high on low-side conversion moves the receiver 1 Hz lower. A larger write mismatch stops tracking and reports both values.

The [moRFeus v1.6 data sheet](https://www.hb9afo.ch/articles/moRFeus/moRFeus_Data_Sheet_v1.6_v2_web.pdf) specifies 30–6,000 MHz at the RF ports and 85–5,400 MHz for the LO. Invalid plans pause updates. For example, centering on 6,000 MHz requires an IF of at least 600 MHz. Losing the connection or choosing **Stop tracking** releases the receiver at its last physical center and leaves the LO at its last setting. The waterfall and tracked VFO return to receiver frequencies together, including when Radio's frequency lock is enabled. Tracking is never saved or automatically rearmed.

## Build and verify

Build the core and Radio together from this revision. Desktop CMake enables the panel when HIDAPI 0.12 or later is found. Use the HIDAPI CMake package or pkg-config. The macOS backend requires hidapi_darwin.h. Check the configure output for `Radio: moRFeus tracking enabled`. Include the HIDAPI dylib in the macOS bundle and verify the installed Radio plug-in resolves it from the bundle. Use `-DRADIO_MORFEUS=OFF` to omit the feature.

With `-DBUILD_TESTING=ON`, the following tests exercise synthetic USB reports and the real SDR++ GUI tuning path with simulated sources. They do not open hardware.

```sh
cmake --build build --target radio radio_morfeus_test radio_morfeus_panel_test
ctest --test-dir build/decoder_modules/radio --output-on-failure
```

For a hardware check, confirm the LCD stays on frequency after scanning. With an RTL-SDR tuner, try a 270 MHz IF and enter 2,408 MHz in SDR++. Check for a 2,408 MHz waterfall center, a 2,138 MHz LO and a receiver center near 270 MHz. Move the VFO inside the capture in normal tuning mode and confirm the LO stays put. Test return to direct reception, then unplug and reconnect with tracking off.
