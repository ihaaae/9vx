# init runs this once; later shell exits are supervised by stock init.
fn halt { /boot/boot -h }
if(test -f /usr/$user/lib/profile.local) . /usr/$user/lib/profile.local
if(test -e /dev/draw/new){
	plumber
	exec rio -i 'window -r 20 20 990 730 acme'
}
if not exec rc -i
