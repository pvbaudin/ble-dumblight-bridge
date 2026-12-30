# Third-party work

## lednetwf_ble

<https://github.com/8none1/lednetwf_ble>, the Home Assistant integration for these lights by Will Cooke
([@8none1](https://github.com/8none1)) and contributors. They worked out the LEDnetWF protocol. Taken from it, at commit
`85bd203`:

- the table of models, the effect names and the scenes in `firmware/lib/lednetwf/src/lw_data.c`
- the commands in `firmware/lib/lednetwf/src/lw_models.c`, rewritten in C
- the reference packets in `firmware/test/test_models/vectors.h`, recorded by running its code

```
MIT License

Copyright (c) 2023 raulgbcr

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## idealLED

<https://github.com/8none1/idealLED>, the Home Assistant integration for iDeal LED lights, also by Will Cooke and
contributors. They worked out that protocol. Taken from it, at commit `f1149fc`:

- the commands, colours and device types in `firmware/lib/lednetwf/src/ideal_led.c`, rewritten in C
- the reference packets in `firmware/test/test_ideal/vectors.h`, recorded by running its code

```
MIT License

Copyright (c) 2023 Will Cooke

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

## cJSON

<https://github.com/DaveGamble/cJSON>, in `firmware/lib/cjson`, with its MIT license in that folder.
