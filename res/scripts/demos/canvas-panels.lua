local state = {}

function setupPanel(w, h, x, y)
	local panel = {}
	panel.layer = canvas:newLayer(w, h)
	panel.layer:setPosition(x, y)
	panel.painter = image.newPainter(panel.layer.image)
	panel.painter:setFill(true)
	panel.painter:setFillColor(0xFFFFFFFF)
	panel.painter:setBlend(false)
	return panel
end

state.left = setupPanel(10, canvas:screenHeight(), -10, 0)
state.right = setupPanel(10, canvas:screenHeight(), canvas:screenWidth(), 0)
state.top = setupPanel(canvas:screenWidth(), 10, 0, -10)
state.bottom = setupPanel(canvas:screenWidth(), 10, 0, canvas:screenHeight())

state.left.painter:drawText("L\ne\nf\nt\n\np\na\nn\ne\nl\n\nt\ne\nx\nt", 5, canvas:screenHeight() / 2, C.ALIGN.VCENTER | C.ALIGN.HCENTER)
state.left.layer:update()
state.right.painter:drawText("R\ni\ng\nh\nt\n\np\na\nn\ne\nl\n\nt\ne\nx\nt", 5, canvas:screenHeight() / 2, C.ALIGN.VCENTER | C.ALIGN.HCENTER)
state.right.layer:update()
state.top.painter:drawText("Top panel text", canvas:screenWidth() / 2, 5, C.ALIGN.VCENTER | C.ALIGN.HCENTER)
state.top.layer:update()
state.bottom.painter:drawText("Bottom panel text", canvas:screenWidth() / 2, 5, C.ALIGN.VCENTER | C.ALIGN.HCENTER)
state.bottom.layer:update()
