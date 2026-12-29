# Presets to share

Each file is the settings of one preset, ready to import:

```sh
vkpost presets list               # these presets and the ones of your config
vkpost presets import sharpen     # adds [sharpen] to your vkPost.conf
vkpost preset sharpen             # switches the running game to it (or the preset key, presetKey)
```

`vkpost presets export NAME FILE` makes a file like these from a preset of your config, with the shader collections it
needs, to share with others. A preset file is a vkPost.conf with the options of one preset and comments:

- `# vkPost preset: NAME`: the name it gets when imported
- the second line: what it is, shown by `vkpost presets list`
- `# needs: COLLECTION (...)`: a shader collection that `vkpost shaders install` downloads; `vkpost presets import`
  says which are missing, and downloads them with `--install-shaders`
